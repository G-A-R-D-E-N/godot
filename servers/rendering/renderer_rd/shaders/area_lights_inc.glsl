// Functions related to area lights

#define M_PI 3.14159265359
#define M_TAU 6.28318530718

float acos_approx(float p_x) {
	float x = min(abs(p_x), 1.0f);
	float res = -0.156583f * x + (M_PI / 2.0);
	res *= sqrt(max(1.0f - x, 0.0f));
	return (p_x >= 0) ? res : M_PI - res;
}

vec3 fetch_ltc_lod(vec2 uv, vec4 texture_rect, float lod, float max_mipmap, texture2D area_light_atlas, sampler texture_sampler) {
	float clamped_max = max(max_mipmap, 0.0);
	float low = clamp(floor(lod), 0.0, max(clamped_max - 1.0, 0.0));
	float high = clamp(low + 1.0, 0.0, clamped_max);
	float blend = high - clamp(lod, low, high);
	vec2 base_pos = texture_rect.xy + clamp(uv, 0.0, 1.0) * texture_rect.zw;
	vec2 rect_max = texture_rect.xy + texture_rect.zw;
	vec2 rect_mid = texture_rect.xy + texture_rect.zw * 0.5;
	vec4 sample_col;
	if (blend >= 1.0 || low == high) {
		vec2 half_texel_low = 0.5 / vec2(max(textureSize(sampler2D(area_light_atlas, texture_sampler), int(low)), ivec2(1)));
		vec2 sample_pos_low = clamp(base_pos, min(texture_rect.xy + half_texel_low, rect_mid), max(rect_max - half_texel_low, rect_mid));
		sample_col = textureLod(sampler2D(area_light_atlas, texture_sampler), sample_pos_low, low);
	} else if (blend <= 0.0) {
		vec2 half_texel_high = 0.5 / vec2(max(textureSize(sampler2D(area_light_atlas, texture_sampler), int(high)), ivec2(1)));
		vec2 sample_pos_high = clamp(base_pos, min(texture_rect.xy + half_texel_high, rect_mid), max(rect_max - half_texel_high, rect_mid));
		sample_col = textureLod(sampler2D(area_light_atlas, texture_sampler), sample_pos_high, high);
	} else {
		vec2 half_texel_low = 0.5 / vec2(max(textureSize(sampler2D(area_light_atlas, texture_sampler), int(low)), ivec2(1)));
		vec2 half_texel_high = 0.5 / vec2(max(textureSize(sampler2D(area_light_atlas, texture_sampler), int(high)), ivec2(1)));
		vec2 sample_pos_low = clamp(base_pos, min(texture_rect.xy + half_texel_low, rect_mid), max(rect_max - half_texel_low, rect_mid));
		vec2 sample_pos_high = clamp(base_pos, min(texture_rect.xy + half_texel_high, rect_mid), max(rect_max - half_texel_high, rect_mid));
		vec4 sample_col_low = textureLod(sampler2D(area_light_atlas, texture_sampler), sample_pos_low, low);
		vec4 sample_col_high = textureLod(sampler2D(area_light_atlas, texture_sampler), sample_pos_high, high);
		sample_col = mix(sample_col_high, sample_col_low, blend);
	}
	return sample_col.rgb * sample_col.a;
}

vec3 integrate_edge_hill(vec3 p0, vec3 p1) {
	// Approximation suggested by Hill and Heitz, calculating the integral of the spherical cosine distribution over the line between p0 and p1.
	// Runs faster than the exact formula of Baum et al. (1989).
	float cosTheta = dot(p0, p1);

	float x = cosTheta;
	float y = abs(x);
	float a = 5.42031 + (3.12829 + 0.0902326 * y) * y;
	float b = 3.45068 + (4.18814 + y) * y;
	float theta_sintheta = a / b;

	if (x < 0.0) {
		theta_sintheta = M_PI * inversesqrt(max(1.0 - x * x, 1e-7)) - theta_sintheta;
	}
	return theta_sintheta * cross(p0, p1);
}

float integrate_edge(vec3 p_proj0, vec3 p_proj1, vec3 p0, vec3 p1) {
	float epsilon = 0.00001;
	bool opposite_sides = dot(p_proj0, p_proj1) < -1.0 + epsilon;
	if (opposite_sides) {
		// calculate the point on the line p0 to p1 that is closest to the vertex (origin)
		vec3 edge = p1 - p0;
		float edge_len2 = dot(edge, edge);
		if (edge_len2 < 1e-12) {
			return 0.0;
		}
		vec3 edge_dir = edge * inversesqrt(edge_len2);
		vec3 half_point_t = p0 - edge_dir * dot(p0, edge_dir);
		float half_len2 = dot(half_point_t, half_point_t);
		if (half_len2 < 1e-12) {
			return 0.0;
		}
		vec3 half_point = half_point_t * inversesqrt(half_len2);

		// Note: "integrate_edge_hill(p_proj0, half_point).y + integrate_edge_hill(half_point, p_proj1).y" code inlined to work around Adreno 650/660 shader compiler bug. Keep in sync with "modules/lightmapper_rd/lm_area_lights_inc.glsl" and "integrate_edge_hill" method.
		float theta_sintheta = 0.0;
		{
			float cosTheta = dot(p_proj0, half_point);

			float x = cosTheta;
			float y = abs(x);
			float a = 5.42031 + (3.12829 + 0.0902326 * y) * y;
			float b = 3.45068 + (4.18814 + y) * y;
			theta_sintheta = a / b;
			if (x < 0.0) {
				theta_sintheta = M_PI * inversesqrt(max(1.0 - x * x, 1e-7)) - theta_sintheta;
			}
		}
		float aa = theta_sintheta * (p_proj0.z * half_point.x - p_proj0.x * half_point.z);
		{
			float cosTheta = dot(half_point, p_proj1);

			float x = cosTheta;
			float y = abs(x);
			float a = 5.42031 + (3.12829 + 0.0902326 * y) * y;
			float b = 3.45068 + (4.18814 + y) * y;
			theta_sintheta = a / b;
			if (x < 0.0) {
				theta_sintheta = M_PI * inversesqrt(max(1.0 - x * x, 1e-7)) - theta_sintheta;
			}
		}
		float bb = theta_sintheta * (half_point.z * p_proj1.x - half_point.x * p_proj1.z);
		return aa + bb;
	} else {
		float cosTheta = dot(p_proj0, p_proj1);

		float x = cosTheta;
		float y = abs(x);
		float a = 5.42031 + (3.12829 + 0.0902326 * y) * y;
		float b = 3.45068 + (4.18814 + y) * y;
		float theta_sintheta = a / b;

		if (x < 0.0) {
			theta_sintheta = M_PI * inversesqrt(max(1.0 - x * x, 1e-7)) - theta_sintheta;
		}
		return theta_sintheta * (p_proj0.z * p_proj1.x - p_proj0.x * p_proj1.z);
	}
}

vec3 fetch_ltc_filtered_texture_with_form_factor(vec4 texture_rect, vec3 L[4], float max_mipmap, texture2D area_light_atlas, sampler texture_sampler) {
	vec3 L0 = normalize(L[0]);
	vec3 L1 = normalize(L[1]);
	vec3 L2 = normalize(L[2]);
	vec3 L3 = normalize(L[3]);

	vec3 F = vec3(0.0); // form factor
	F += integrate_edge_hill(L0, L1);
	F += integrate_edge_hill(L1, L2);
	F += integrate_edge_hill(L2, L3);
	F += integrate_edge_hill(L3, L0);

	vec2 uv;
	float lod = 0.0;

	if (dot(F, F) < 1e-16) {
		uv = vec2(0.5);
		lod = max_mipmap;
	} else {
		vec3 lx = L[1] - L[0];
		vec3 ly = L[3] - L[0];
		vec3 ln = cross(lx, ly);

		float dist_x_area = dot(L[0], ln);
		float d = dist_x_area / dot(F, ln);
		vec3 isec = d * F;
		vec3 li = isec - L[0]; // light to intersection

		float dot_lxy = dot(lx, ly);
		float inv_dot_lxlx = 1.0 / dot(lx, lx);
		vec3 ly_ = vec3(ly - lx * dot_lxy * inv_dot_lxlx); // can't be computed with half precision
		uv.y = dot(vec3(li), ly_) / dot(ly_, ly_);
		uv.x = dot(vec3(li), lx) * inv_dot_lxlx - dot_lxy * inv_dot_lxlx * uv.y;

		lod = (11.0 + log2(abs(dist_x_area)) - 0.75 * log2(dot(ln, ln))) * (1.0 / log2(3.0));
	}
	return fetch_ltc_lod(vec2(1.0) - uv, texture_rect, lod, max_mipmap, area_light_atlas, texture_sampler);
}

// Form factor function for area light, taken from Urena, Fajardo, et.al. (2013): An Area-Preserving Parametrization for Spherical Rectangles
float quad_solid_angle(vec3 L[4]) {
	// The solid angle of a spherical rectangle is the difference of the sum of its angles
	// and the sum of the angles of a plane rectangle (2*PI)
	vec3 c1 = cross(L[0], L[1]);
	vec3 c2 = cross(L[1], L[2]);
	vec3 c3 = cross(L[2], L[3]);
	vec3 c4 = cross(L[3], L[0]);
	float l1 = dot(c1, c1);
	float l2 = dot(c2, c2);
	float l3 = dot(c3, c3);
	float l4 = dot(c4, c4);
	if (min(min(l1, l2), min(l3, l4)) < 1e-12) {
		return 0.0;
	}
	vec3 n0 = c1 * inversesqrt(l1);
	vec3 n1 = c2 * inversesqrt(l2);
	vec3 n2 = c3 * inversesqrt(l3);
	vec3 n3 = c4 * inversesqrt(l4);
	float g0 = acos(clamp(dot(-n0, n1), -1.0, 1.0));
	float g1 = acos(clamp(dot(-n1, n2), -1.0, 1.0));
	float g2 = acos(clamp(dot(-n2, n3), -1.0, 1.0));
	float g3 = acos(clamp(dot(-n3, n0), -1.0, 1.0));

	float angle_sum = g0 + g1 + g2 + g3;

	return (angle_sum > M_TAU) ? min(angle_sum - M_TAU, M_TAU) : 0.0;
}

void clip_quad_to_horizon(inout vec3 L[5], out int vertex_count) {
	// detect clipping config
	int config = 0;
	if (L[0].y > 0.0) {
		config += 1;
	}
	if (L[1].y > 0.0) {
		config += 2;
	}
	if (L[2].y > 0.0) {
		config += 4;
	}
	if (L[3].y > 0.0) {
		config += 8;
	}

	// clip
	vertex_count = 0;

	if (config == 0) {
		// clip all
	} else if (config == 1) { // V1 clip V2 V3 V4
		vertex_count = 3;
		L[1] = -L[1].y * L[0] + L[0].y * L[1];
		L[2] = -L[3].y * L[0] + L[0].y * L[3];
	} else if (config == 2) { // V2 clip V1 V3 V4
		vertex_count = 3;
		L[0] = -L[0].y * L[1] + L[1].y * L[0];
		L[2] = -L[2].y * L[1] + L[1].y * L[2];
	} else if (config == 3) { // V1 V2 clip V3 V4
		vertex_count = 4;
		L[2] = -L[2].y * L[1] + L[1].y * L[2];
		L[3] = -L[3].y * L[0] + L[0].y * L[3];
	} else if (config == 4) { // V3 clip V1 V2 V4
		vertex_count = 3;
		L[0] = -L[3].y * L[2] + L[2].y * L[3];
		L[1] = -L[1].y * L[2] + L[2].y * L[1];
	} else if (config == 5) { // V1 V3 clip V2 V4) impossible
		vertex_count = 0;
	} else if (config == 6) { // V2 V3 clip V1 V4
		vertex_count = 4;
		L[0] = -L[0].y * L[1] + L[1].y * L[0];
		L[3] = -L[3].y * L[2] + L[2].y * L[3];
	} else if (config == 7) { // V1 V2 V3 clip V4
		vertex_count = 5;
		L[4] = -L[3].y * L[0] + L[0].y * L[3];
		L[3] = -L[3].y * L[2] + L[2].y * L[3];
	} else if (config == 8) { // V4 clip V1 V2 V3
		vertex_count = 3;
		L[0] = -L[0].y * L[3] + L[3].y * L[0];
		L[1] = -L[2].y * L[3] + L[3].y * L[2];
		L[2] = L[3];
	} else if (config == 9) { // V1 V4 clip V2 V3
		vertex_count = 4;
		L[1] = -L[1].y * L[0] + L[0].y * L[1];
		L[2] = -L[2].y * L[3] + L[3].y * L[2];
	} else if (config == 10) { // V2 V4 clip V1 V3) impossible
		vertex_count = 0;
	} else if (config == 11) { // V1 V2 V4 clip V3
		vertex_count = 5;
		L[4] = L[3];
		L[3] = -L[2].y * L[3] + L[3].y * L[2];
		L[2] = -L[2].y * L[1] + L[1].y * L[2];
	} else if (config == 12) { // V3 V4 clip V1 V2
		vertex_count = 4;
		L[1] = -L[1].y * L[2] + L[2].y * L[1];
		L[0] = -L[0].y * L[3] + L[3].y * L[0];
	} else if (config == 13) { // V1 V3 V4 clip V2
		vertex_count = 5;
		L[4] = L[3];
		L[3] = L[2];
		L[2] = -L[1].y * L[2] + L[2].y * L[1];
		L[1] = -L[1].y * L[0] + L[0].y * L[1];
	} else if (config == 14) { // V2 V3 V4 clip V1
		vertex_count = 5;
		L[4] = -L[0].y * L[3] + L[3].y * L[0];
		L[0] = -L[0].y * L[1] + L[1].y * L[0];
	} else if (config == 15) { // V1 V2 V3 V4
		vertex_count = 4;
	}

	if (vertex_count == 3) {
		L[3] = L[0];
	}
	if (vertex_count == 4) {
		L[4] = L[0];
	}
}

float ltc_integrate_clipped_quad(vec3 L[5], vec3 L_proj[5], int vertices_above_horizon) {
	float I;
	I = integrate_edge(L_proj[0], L_proj[1], L[0], L[1]);
	I += integrate_edge(L_proj[1], L_proj[2], L[1], L[2]);
	I += integrate_edge(L_proj[2], L_proj[3], L[2], L[3]);
	if (vertices_above_horizon >= 4) {
		I += integrate_edge(L_proj[3], L_proj[4], L[3], L[4]);
	}
	if (vertices_above_horizon == 5) {
		I += integrate_edge(L_proj[4], L_proj[0], L[4], L[0]);
	}
	return abs(I);
}

void ltc_evaluate(vec3 normal, vec3 eye_vec, mat3 M_inv, vec3 points[4], vec4 texture_rect, float max_mipmap, texture2D area_light_atlas, sampler texture_sampler, out float integral, out vec3 tex_color) {
	// default is white
	tex_color = vec3(1.0);
	// construct the orthonormal basis around the normal vector
	vec3 x, z;
	vec3 view_proj = eye_vec - normal * dot(eye_vec, normal);
	float view_proj_len2 = dot(view_proj, view_proj);
	if (view_proj_len2 < 1e-10) {
		vec3 fallback = abs(normal.z) < 0.7 ? vec3(0.0, 0.0, -1.0) : vec3(1.0, 0.0, 0.0);
		view_proj = fallback - normal * dot(fallback, normal);
		view_proj_len2 = dot(view_proj, view_proj);
	}
	z = -view_proj * inversesqrt(max(view_proj_len2, 1e-12));
	x = cross(normal, z);

	// rotate area light in (T1, normal, T2) basis
	M_inv = M_inv * transpose(mat3(x, normal, z));

	vec3 L[5];
	L[0] = M_inv * points[0];
	L[1] = M_inv * points[1];
	L[2] = M_inv * points[2];
	L[3] = M_inv * points[3];

	bool has_tex = texture_rect != vec4(0.0);
	vec3 L_unclipped[4];
	if (has_tex) {
		L_unclipped[0] = L[0];
		L_unclipped[1] = L[1];
		L_unclipped[2] = L[2];
		L_unclipped[3] = L[3];
	}

	int n;
	clip_quad_to_horizon(L, n);
	if (n == 0) {
		integral = 0.0;
		return;
	}

	vec3 L_proj[5];
	L_proj[0] = normalize(L[0]);
	L_proj[1] = normalize(L[1]);
	L_proj[2] = normalize(L[2]);
	L_proj[3] = (n >= 4) ? normalize(L[3]) : L_proj[0];
	L_proj[4] = (n == 5) ? normalize(L[4]) : L_proj[0];

	if (has_tex) {
		tex_color = vec3(fetch_ltc_filtered_texture_with_form_factor(texture_rect, L_unclipped, max_mipmap, area_light_atlas, texture_sampler));
	}

	// Prevent abnormal values when the light goes through (or close to) the fragment
	vec3 pcross = cross(L_proj[0] - L_proj[1], L_proj[2] - L_proj[1]);
	float pdot = dot(pcross, L_proj[0]);
	if (pdot * pdot < 1e-20 * dot(pcross, pcross)) {
		// we could just return black, but that would lead to some black pixels in front of the light.
		// Better, we check if the fragment is on the light, and return white if so.
		vec3 r10 = points[0] - points[1];
		vec3 r12 = points[2] - points[1];
		float alpha = -dot(points[1], r10) / dot(r10, r10);
		float beta = -dot(points[1], r12) / dot(r12, r12);
		if (0.0 < alpha && alpha < 1.0 && 0.0 < beta && beta < 1.0) { // fragment is on light {
			integral = 1.0;
			return;
		} else {
			integral = 0.0;
			return;
		}
	}

	float I = ltc_integrate_clipped_quad(L, L_proj, n);
	integral = I * (1.0 / M_TAU);
}

void ltc_evaluate_specular(vec3 normal, vec3 eye_vec, float roughness, vec3 points[4], vec4 texture_rect, float max_mipmap, texture2D area_light_atlas, sampler texture_sampler, sampler lut_sampler, texture2D ltc_lut1, texture2D ltc_lut2, out float ltc_specular, out vec2 fresnel, out vec3 ltc_specular_tex_color) {
	float theta = acos_approx(clamp(dot(normal, eye_vec), 0.0, 1.0));
	const float LTC_LUT_SIZE = float(64.0);
	vec2 lut_pos = vec2(max(roughness, float(0.02)), theta * (2.0 / M_PI));
	vec2 lut_uv = vec2(lut_pos * (float(63.0) / LTC_LUT_SIZE) + vec2(float(0.5) / LTC_LUT_SIZE)); // offset by 1 pixel
	vec4 M_brdf_abcd = texture(sampler2D(ltc_lut1, lut_sampler), lut_uv);
	vec3 M_brdf_e_mag_fres = texture(sampler2D(ltc_lut2, lut_sampler), lut_uv).xyz;
	float det = M_brdf_abcd.x * M_brdf_e_mag_fres.x - M_brdf_abcd.y * M_brdf_abcd.w;
	float inv_det_z = 1.0 / (det * M_brdf_abcd.z);
	float scale = M_brdf_abcd.z * inv_det_z;

	mat3 M_inv = mat3(
			vec3(0, 0, det * inv_det_z),
			vec3(-M_brdf_abcd.w * scale, M_brdf_abcd.x * scale, 0),
			vec3(-M_brdf_e_mag_fres.x * scale, M_brdf_abcd.y * scale, 0));

	ltc_evaluate(normal, eye_vec, M_inv, points, texture_rect, max_mipmap, area_light_atlas, texture_sampler, ltc_specular, ltc_specular_tex_color);
	fresnel = vec2(M_brdf_e_mag_fres.yz);
}

void ltc_evaluate_diff(vec3 normal, vec3 points[4], vec4 texture_rect, float max_mipmap, texture2D area_light_atlas, sampler texture_sampler, out float integral, out vec3 tex_color) {
	// default is white
	tex_color = vec3(1.0);
	// construct the orthonormal basis around the normal vector
	vec3 x, z;
	vec3 eye_vec = abs(normal.z) < 0.7 ? vec3(0.0, 0.0, -1.0) : vec3(1.0, 0.0, 0.0);
	z = -normalize(eye_vec - normal * dot(eye_vec, normal)); // expanding the angle between view and normal vector to 90 degrees, this gives a normal vector
	x = cross(normal, z);

	// rotate area light in (T1, normal, T2) basis
	mat3 M_inv = transpose(mat3(x, normal, z));

	vec3 L[5];
	L[0] = M_inv * points[0];
	L[1] = M_inv * points[1];
	L[2] = M_inv * points[2];
	L[3] = M_inv * points[3];

	bool has_tex = texture_rect != vec4(0.0);
	vec3 L_unclipped[4];
	if (has_tex) {
		L_unclipped[0] = L[0];
		L_unclipped[1] = L[1];
		L_unclipped[2] = L[2];
		L_unclipped[3] = L[3];
	}

	int n;
	clip_quad_to_horizon(L, n);
	if (n == 0) {
		integral = 0.0;
		return;
	}

	vec3 L_proj[5];
	L_proj[0] = normalize(L[0]);
	L_proj[1] = normalize(L[1]);
	L_proj[2] = normalize(L[2]);
	L_proj[3] = (n >= 4) ? normalize(L[3]) : L_proj[0];
	L_proj[4] = (n == 5) ? normalize(L[4]) : L_proj[0];

	// Prevent abnormal values when the light goes through (or close to) the fragment
	vec3 pcross = cross(L_proj[0] - L_proj[1], L_proj[2] - L_proj[1]);
	float pdot = dot(pcross, L_proj[0]);
	if (pdot * pdot < 1e-20 * dot(pcross, pcross)) {
		// we could just return black, but that would lead to some black pixels in front of the light.
		// for global illumination that shouldn't cause any visual artifacts
		integral = 0.0;
		return;
	}

	if (has_tex) {
		tex_color = fetch_ltc_filtered_texture_with_form_factor(texture_rect, L_unclipped, max_mipmap, area_light_atlas, texture_sampler);
	}

	float I = ltc_integrate_clipped_quad(L, L_proj, n);
	integral = I; // no division by (2.0 * M_PI) for GI calculations
}
