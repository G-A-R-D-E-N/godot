layout(set = 0, binding = 46, std140) uniform OwnSurfaceUniforms {
	vec4 glow;
	vec4 weather;
	vec4 weather_more;
	vec4 roof_rect;
	vec4 fall_velocity;
} own_surface;

layout(set = 0, binding = 47, std430) readonly buffer InstanceParamsBuffer {
	vec4 data[];
} instance_params;

layout(set = 0, binding = 48, std430) readonly buffer SurfaceBatchBuffer {
	VisbufSurfaceBatch items[];
} surface_batches;

layout(set = 0, binding = 49) uniform texture2D snow_texture;
layout(set = 0, binding = 50) uniform texture2D ice_texture;
layout(set = 0, binding = 51) uniform texture2D puddle_texture;
layout(set = 0, binding = 52) uniform texture2D roof_texture;

vec4 own_glow(VisbufMaterialDesc p_mat, uint p_batch, vec2 p_uv, vec2 p_duv_dx, vec2 p_duv_dy) {
	vec3 color = p_mat.emission_color_min.rgb;
	float strength = p_mat.emission_max;
	float scale = own_surface.glow.x;
	float bounce = own_surface.glow.z * (float(p_mat.instance_params >> 20u) * (1.0 / 4095.0));
	if ((p_mat.extra_flags & 128u) == 0u) {
		scale *= own_surface.glow.y;
	}
	if ((p_mat.instance_params & 0xFFFFFu) != 0xFFFFFu) {
		uint first = surface_batches.items[p_batch].instance_row;
		if (first != 0xFFFFFFFFu) {
			uvec4 at = (uvec4(p_mat.instance_params) >> uvec4(0u, 5u, 10u, 15u)) & 31u;
			scale *= at.x != 31u ? instance_params.data[first + at.x].x : 1.0;
			scale *= at.y != 31u ? instance_params.data[first + at.y].x : 1.0;
			bounce *= at.w != 31u ? instance_params.data[first + at.w].x : 1.0;
			vec4 placed = at.z != 31u ? instance_params.data[first + at.z] : vec4(0.0);
			color = placed.a > 0.0 ? placed.rgb : color;
		}
	}
	if ((p_mat.extra_flags & 1024u) != 0u && p_mat.emission_tex_index < uint(VGEO_MAX_TEXTURES)) {
		vec4 tex = textureGrad(sampler2D(bindless_textures[nonuniformEXT(p_mat.emission_tex_index)], linear_repeat_sampler), p_uv, p_duv_dx, p_duv_dy);
		color *= tex.rgb;
		strength = mix(p_mat.emission_color_min.w, strength, tex.a);
	}
	return vec4(color * (strength * scale), bounce);
}

float own_hash21(vec2 p) {
	vec3 p3 = fract(vec3(p.xyx) * 0.1031);
	p3 += dot(p3, p3.yzx + 33.33);
	return fract((p3.x + p3.y) * p3.z);
}

vec2 own_hash22(vec2 p) {
	vec3 p3 = fract(vec3(p.xyx) * vec3(0.1031, 0.1030, 0.0973));
	p3 += dot(p3, p3.yzx + 33.33);
	return fract((p3.xx + p3.yz) * p3.zy);
}

vec3 own_noise_grad(vec2 p) {
	vec2 i = floor(p);
	vec2 f = fract(p);
	vec2 u = f * f * (3.0 - 2.0 * f);
	vec2 du = 6.0 * f * (1.0 - f);
	float a = own_hash21(i);
	float b = own_hash21(i + vec2(1.0, 0.0));
	float c = own_hash21(i + vec2(0.0, 1.0));
	float d = own_hash21(i + vec2(1.0, 1.0));
	float k1 = b - a;
	float k2 = c - a;
	float k3 = a - b - c + d;
	return vec3(a + k1 * u.x + k2 * u.y + k3 * u.x * u.y, du.x * (k1 + k3 * u.y), du.y * (k2 + k3 * u.x));
}

float own_noise(vec2 p) {
	vec2 i = floor(p);
	vec2 f = fract(p);
	vec2 u = f * f * (3.0 - 2.0 * f);
	float a = own_hash21(i);
	float b = own_hash21(i + vec2(1.0, 0.0));
	float c = own_hash21(i + vec2(0.0, 1.0));
	float d = own_hash21(i + vec2(1.0, 1.0));
	float k1 = b - a;
	float k2 = c - a;
	float k3 = a - b - c + d;
	return a + k1 * u.x + k2 * u.y + k3 * u.x * u.y;
}

float own_fbm(vec2 p) {
	float v = 0.0;
	float a = 0.55;
	for (int i = 0; i < 3; i++) {
		v += a * own_noise(p);
		p = p * 2.07 + vec2(13.7, 7.3);
		a *= 0.45;
	}
	return v;
}

const mat2 OWN_TURN_DRIFT = mat2(0.80, 0.60, -0.60, 0.80);
const mat2 OWN_TURN_SNOW = mat2(0.42, -0.91, 0.91, 0.42);
const mat2 OWN_TURN_ICE = mat2(0.7986, 0.6018, -0.6018, 0.7986);

vec3 own_snow_drift(vec2 p_xz) {
	vec2 u = OWN_TURN_DRIFT * p_xz;
	vec2 s0 = vec2(0.085, 0.26);
	vec2 s1 = vec2(0.32, 0.88);
	vec3 n0 = own_noise_grad(u * s0 + vec2(4.1, 13.7));
	vec3 n1 = own_noise_grad(u * s1 + vec2(17.3, 9.1));
	vec3 n2 = own_noise_grad(p_xz * 2.2 + vec2(7.9, 2.3));
	float h = n0.x * 0.56 + n1.x * 0.34 + n2.x * 0.10;
	vec2 gu = n0.yz * s0 * 0.56 + n1.yz * s1 * 0.34;
	return vec3(h, gu * OWN_TURN_DRIFT + n2.yz * (2.2 * 0.10));
}

vec4 own_snow_sample(vec2 p_xz, vec2 p_dx, vec2 p_dy) {
	mat2 t0 = OWN_TURN_DRIFT * 0.26;
	mat2 t1 = OWN_TURN_SNOW * 0.13;
	vec4 s0 = textureGrad(sampler2D(snow_texture, linear_repeat_sampler), t0 * p_xz, t0 * p_dx, t0 * p_dy);
	vec4 s1 = textureGrad(sampler2D(snow_texture, linear_repeat_sampler), t1 * p_xz + vec2(0.37, 0.61), t1 * p_dx, t1 * p_dy);
	vec2 bend = ((s0.rg * 2.0 - 1.0) * OWN_TURN_DRIFT) * 0.68 + ((s1.rg * 2.0 - 1.0) * OWN_TURN_SNOW) * 0.32;
	return vec4(bend, s0.b * 0.62 + s1.b * 0.38, s0.a * 0.65 + s1.a * 0.35);
}

vec4 own_ice_sample(vec2 p_xz, vec2 p_dx, vec2 p_dy) {
	mat2 t1 = OWN_TURN_ICE * 0.31;
	vec4 s0 = textureGrad(sampler2D(ice_texture, linear_repeat_sampler), p_xz * 0.58, p_dx * 0.58, p_dy * 0.58);
	vec4 s1 = textureGrad(sampler2D(ice_texture, linear_repeat_sampler), t1 * p_xz + vec2(0.41, 0.23), t1 * p_dx, t1 * p_dy);
	float w = smoothstep(0.25, 0.75, own_noise(p_xz * 0.19 + vec2(5.3, 11.7)));
	float w45 = w * 0.45;
	vec2 bend = mix(s0.rg * 2.0 - 1.0, (s1.rg * 2.0 - 1.0) * OWN_TURN_ICE, w45);
	return vec4(bend, mix(s0.b, s1.b, w45), max(s0.a, s1.a * (0.45 + 0.55 * w)));
}

float own_snow_glitter(vec2 p_xz, vec3 p_view, float p_distance) {
	if (p_distance >= 16.0) {
		return 0.0;
	}
	float near = 1.0 - smoothstep(4.5, 16.0, p_distance);
	if (near <= 0.01) {
		return 0.0;
	}
	vec2 gp = p_xz * 26.0;
	vec2 cell = floor(gp);
	if (own_hash21(cell + vec2(3.1, 7.7)) < 0.76) {
		return 0.0;
	}
	vec2 rnd = own_hash22(cell);
	vec2 dp = (gp - cell) - (0.2 + 0.6 * rnd);
	float d2 = dot(dp, dp);
	if (d2 >= 0.34 * 0.34) {
		return 0.0;
	}
	float point = 1.0 - smoothstep(0.14, 0.34, sqrt(d2));
	if (point <= 0.0) {
		return 0.0;
	}
	vec3 facet = normalize(vec3((rnd.x - 0.5) * 1.35, 0.78, (rnd.y - 0.5) * 1.35));
	float flash = smoothstep(0.84, 0.98, dot(facet, normalize(p_view + vec3(0.0, 0.45, 0.0))));
	return near * point * flash;
}

float own_puddle_sample(vec2 p_xz, vec2 p_dx, vec2 p_dy) {
	mat2 t1 = OWN_TURN_ICE * 0.088;
	float p0 = textureGrad(sampler2D(puddle_texture, linear_repeat_sampler), p_xz * 0.145, p_dx * 0.145, p_dy * 0.145).r;
	float p1 = textureGrad(sampler2D(puddle_texture, linear_repeat_sampler), t1 * p_xz + vec2(0.37, 0.61), t1 * p_dx, t1 * p_dy).r;
	float macro = own_fbm(p_xz * 0.055 + vec2(2.7, 8.9));
	return clamp(clamp(p0 * 0.62 + p1 * 0.38, 0.0, 1.0) * (0.64 + 0.72 * macro), 0.0, 1.0);
}

vec2 own_ripple_layer(vec2 p_uv, float p_time) {
	vec2 cell = floor(p_uv);
	vec2 local = fract(p_uv);
	vec2 grad = vec2(0.0);
	for (int oy = -1; oy <= 1; oy++) {
		for (int ox = -1; ox <= 1; ox++) {
			vec2 offset = vec2(float(ox), float(oy));
			vec2 rnd = own_hash22(cell + offset);
			float phase = fract(p_time + rnd.x);
			vec2 delta = local - (offset + 0.15 + 0.70 * rnd);
			float dist_sq = dot(delta, delta);
			float inv_dist = dist_sq > 1e-8 ? inversesqrt(dist_sq) : 0.0;
			float ring = dist_sq * inv_dist - phase * 0.80;
			float one_m_p = 1.0 - phase;
			float env = smoothstep(0.0, 0.06, phase) * (one_m_p * one_m_p) * exp2(ring * ring * (-44.0 * 1.44269504));
			grad += (delta * inv_dist) * (sin(ring * 34.0) * env);
		}
	}
	return grad;
}

vec2 own_ripples(vec2 p_xz, float p_time, float p_intensity) {
	vec2 g0 = own_ripple_layer(p_xz * 1.15, p_time * 0.96);
	vec2 g1 = own_ripple_layer(p_xz * 2.05 + vec2(5.3, 11.7), p_time * 1.28 + 0.37);
	vec2 g2 = own_ripple_layer(p_xz * 3.20 + vec2(13.1, 3.9), p_time * 1.56 + 0.71);
	return (g0 * 0.56 + g1 * 0.44 + g2 * 0.30) * (0.86 * p_intensity);
}

float own_open_sky_at(vec3 p_pos, vec2 p_roof_base, vec2 p_inv_roof_size, vec2 p_size, vec2 p_inv_size) {
	vec2 uv = (p_pos.xz - p_roof_base) * p_inv_roof_size;
	if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) {
		return 1.0;
	}
	vec2 at = uv * p_size - vec2(0.5);
	vec2 i0 = floor(at);
	vec2 f = clamp(at - i0, vec2(0.0), vec2(1.0));
	vec4 roofs = textureGather(sampler2D(roof_texture, clamp_linear_sampler), (i0 + vec2(1.0)) * p_inv_size, 0);
	vec4 open4 = mix(vec4(1.0), clamp((vec4(p_pos.y) - (roofs - vec4(0.20))) * (1.0 / 0.40), vec4(0.0), vec4(1.0)), greaterThan(roofs, vec4(-1e5)));
	return mix(mix(open4.w, open4.z, f.x), mix(open4.x, open4.y, f.x), f.y);
}

float own_open_sky(vec3 p_start, vec3 p_pos) {
	if (own_surface.weather_more.w <= 0.5 || own_surface.roof_rect.z <= 0.001 || own_surface.roof_rect.w <= 0.001) {
		return 1.0;
	}
	vec3 fall = own_surface.fall_velocity.xyz;
	float slope = fall.y < -0.0001 ? 1.0 / -fall.y : 0.0;
	vec2 roof_base = own_surface.roof_rect.xy + fall.xz * slope;
	vec2 inv_roof_size = 1.0 / own_surface.roof_rect.zw;
	vec2 size = vec2(textureSize(sampler2D(roof_texture, linear_repeat_sampler), 0));
	vec2 inv_size = 1.0 / size;
	float w0 = own_fbm(p_pos.xz * 0.55 + vec2(p_pos.y * 0.42, 3.7)) - 0.5;
	float w1 = own_noise(p_pos.xz * 1.85 + vec2(11.3, -p_pos.y * 1.05)) - 0.5;
	float turn = (w0 * 2.6 + w1 * 1.6) * 3.14159265;
	float most = 0.26 * (1.0 + 0.22 * w0);
	vec3 from = p_start + vec3(w0 * 0.08, w1 * 0.06, -w0 * 0.07 + w1 * 0.05);
	const float SKY_SQRT_FI[4] = float[4](0.353553391, 0.612372436, 0.790569415, 0.935414347);
	const float SKY_Y[4] = float[4](-0.07, -0.01652476, 0.03695048, -0.04957428);
	const float SKY_W[4] = float[4](0.866104247, 0.649696466, 0.487361077, 0.365587365);
	const float INV_SKY_W_SUM = 0.422163739;
	const float GA_C = -0.737368878;
	const float GA_S = 0.675490294;
	vec2 rot = vec2(cos(turn), sin(turn));
	float sum = 0.0;
	for (int i = 0; i < 4; i++) {
		float r = most * SKY_SQRT_FI[i];
		sum += own_open_sky_at(from + vec3(rot.x * r, SKY_Y[i], rot.y * r), roof_base, inv_roof_size, size, inv_size) * SKY_W[i];
		rot = vec2(rot.x * GA_C - rot.y * GA_S, rot.x * GA_S + rot.y * GA_C);
	}
	return smoothstep(0.04, 0.96, clamp(sum * INV_SKY_W_SUM, 0.0, 1.0));
}

struct OwnSurface {
	vec3 albedo;
	vec3 normal;
	float roughness;
	float metallic;
	float specular_weight;
	float specular_ior;
	vec3 specular_color;
	float edge_share;
};

struct OwnPlace {
	vec3 position;
	vec3 geo_normal;
	vec3 view;
	vec3 position_dx;
	vec3 position_dy;
	vec3 normal_dx;
	vec3 normal_dy;
	float occlusion;
	float distance;
	bool allow_puddles;
	float bare_ior;
	vec2 coat;
};

void own_index_from_strength(inout OwnSurface s) {
	if (s.specular_ior >= 0.0001) {
		return;
	}
	vec3 strength = s.specular_color * s.specular_weight;
	vec3 mirror = compat_reflectance(strength);
	float peak = max(mirror.r, max(mirror.g, mirror.b));
	float root = sqrt(min(peak, 0.9));
	s.specular_ior = (1.0 + root) / (1.0 - root);
	s.specular_color = peak > 1e-4 ? mirror * (1.0 / peak) : vec3(1.0);
	s.specular_weight = 1.0;
	s.edge_share = clamp(max(strength.r, max(strength.g, strength.b)), 0.0, 1.0);
}

void own_weather(inout OwnSurface s, OwnPlace p_at) {
	float puddle_level = own_surface.weather.y;
	float snow_depth = own_surface.weather.z;
	float rain = clamp(own_surface.weather.w, 0.0, 1.0);
	float ice_level = own_surface.weather_more.y;
	bool has_textures = own_surface.weather_more.z > 0.5;
	vec2 xz = p_at.position.xz;
	vec3 world_n = s.normal;
	vec3 geo_n = p_at.geo_normal;
	float wall = 1.0 - smoothstep(0.25, 0.55, abs(geo_n.y));
	float shelter = own_open_sky(p_at.position + vec3(geo_n.x, 0.0, geo_n.z) * mix(0.06, 0.12, wall), p_at.position);
	if (own_surface.weather_more.w <= 0.5) {
		shelter *= smoothstep(0.18, 0.72, clamp(p_at.occlusion, 0.0, 1.0));
	}
	if (shelter <= 0.0) {
		return;
	}
	float dielectric = 1.0 - clamp(s.metallic, 0.0, 1.0);
	float dry_rough = s.roughness;
	float porosity = clamp(dry_rough * 0.85 + 0.15, 0.0, 1.0) * dielectric;
	s.specular_ior = p_at.bare_ior;
	float coat_weight = p_at.coat.x;
	float coat_ior = p_at.coat.y;

	float wet = clamp(own_surface.weather.x, 0.0, 1.0) * mix(0.22, 1.0, smoothstep(-0.12, 0.45, world_n.y)) * shelter;
	if (wet > 0.001) {
		s.albedo *= mix(1.0, mix(0.84, 0.34, porosity), wet);
		float sloped_drain = 1.0 - smoothstep(0.982, 0.997, abs(geo_n.y));
		float film = wet * mix(0.42, 1.0, smoothstep(0.0, 0.65, world_n.y)) * smoothstep(-0.18, 0.08, world_n.y);
		if (film > 0.001) {
			float porous_matte = smoothstep(0.38, 0.88, porosity);
			float wet_target_rough = min(dry_rough, mix(0.14, 0.52, porosity) + 0.08 * sloped_drain);
			s.roughness = mix(s.roughness, wet_target_rough, film * mix(0.78, 0.45, porous_matte));
			own_index_from_strength(s);
			s.edge_share = mix(s.edge_share, 1.0, film);
			s.specular_ior = mix(s.specular_ior, 1.33, film * dielectric * mix(0.75, 0.35, porous_matte));
			s.specular_weight = max(s.specular_weight, mix(s.specular_weight, 1.0, film * dielectric * (1.0 - 0.55 * porous_matte)));
			float water_coat = film * mix(0.62, 0.08, porous_matte) * mix(1.0, 0.45, sloped_drain);
			if (water_coat > coat_weight) {
				coat_weight = mix(coat_weight, 1.0, water_coat);
				coat_ior = 1.33;
			}
			float smooth_w = clamp(film * mix(0.42, 0.18, porous_matte), 0.0, 0.82) * smoothstep(0.38, 0.78, dry_rough) * dielectric;
			s.normal = normalize(mix(world_n, geo_n, smooth_w * 0.38));
		}
	}

	float flat_up = p_at.allow_puddles && puddle_level > 0.001 ? smoothstep(0.910, 0.985, geo_n.y) * shelter : 0.0;
	if (flat_up > 0.001) {
		float dx2 = dot(p_at.position_dx, p_at.position_dx);
		float dy2 = dot(p_at.position_dy, p_at.position_dy);
		float curv = -(dot(p_at.position_dx, p_at.normal_dx) / max(dx2, 1e-6) + dot(p_at.position_dy, p_at.normal_dy) / max(dy2, 1e-6));
		float curv_fade = 1.0 - smoothstep(0.15, 0.85, sqrt(dx2) + sqrt(dy2));
		float seam_guard = 1.0 - smoothstep(0.012, 0.055, length(p_at.normal_dx) + length(p_at.normal_dy));
		float curv_term = clamp(curv, -0.22, 0.22) * 0.18 * curv_fade * seam_guard;
		float alb_luma = dot(s.albedo, vec3(0.2126, 0.7152, 0.0722));
		float crack_cue = (1.0 - smoothstep(0.05, 0.24, alb_luma)) * 0.09 * dielectric;
		float micro_h = own_noise(xz * 1.15 + vec2(4.3, 9.1)) * 0.11 + own_noise(xz * 0.42 + vec2(11.7, 2.9)) * 0.14;
		float fill = clamp(puddle_level, 0.0, 1.0);
		float crev_bias = crack_cue * mix(1.0, 0.45, smoothstep(0.55, 0.95, fill));
		float basin = clamp(own_fbm(xz * 0.28) * 0.70 + micro_h + curv_term + crev_bias, 0.0, 1.0);
		float vein_damp = 0.0;
		if (has_textures) {
			float mask = own_puddle_sample(xz, p_at.position_dx.xz, p_at.position_dy.xz);
			vein_damp = smoothstep(0.04, 0.34, mask) * (1.0 - smoothstep(0.36, 0.56, mask)) * flat_up * fill;
			basin = clamp(mix(basin, mask, 0.68) + curv_term * 0.65 + crev_bias * 0.55, 0.0, 1.0);
		}
		float surf_pore = clamp((1.0 - dry_rough) * 0.42 + (1.0 - smoothstep(0.05, 0.32, alb_luma)) * 0.36 + (1.0 - abs(dot(world_n, geo_n))) * 1.35, 0.0, 1.0);
		float pore_n = own_noise(xz * 7.5 + vec2(3.1, 8.7)) * 0.60 + own_noise(xz * 19.5 + vec2(12.4, 1.9)) * 0.40;
		float basin_shore = clamp(basin + (surf_pore - 0.38) * 0.085 + (pore_n - 0.5) * 0.095, 0.0, 1.0);
		float soil_damp = 1.0 - smoothstep(0.68, 0.94, porosity) * 0.65;
		float edge = 0.61 - fill * 0.42 + 0.06 * porosity;
		float puddle = smoothstep(edge - 0.072, edge + 0.095, basin_shore) * flat_up * soil_damp;
		float rim = clamp(max(smoothstep(edge - 0.235, edge - 0.015, basin_shore) * (1.0 - puddle) * flat_up * fill, vein_damp * 0.90), 0.0, 1.0);
		if (rim > 0.001) {
			s.albedo *= mix(1.0, 0.84, rim * dielectric);
			s.roughness = mix(s.roughness, min(dry_rough, mix(0.12, 0.34, porosity)), rim);
		}
		if (puddle > 0.001) {
			s.albedo *= mix(1.0, 0.76, puddle * dielectric);
			s.roughness = mix(s.roughness, mix(0.005, 0.015, rain) + 0.005 * micro_h, puddle);
			own_index_from_strength(s);
			s.edge_share = mix(s.edge_share, 1.0, puddle);
			s.specular_ior = mix(s.specular_ior, 1.333, puddle);
			s.specular_weight = mix(s.specular_weight, 0.98, puddle);
			s.metallic = mix(s.metallic, s.metallic * 0.25, puddle);
			coat_weight = max(coat_weight, puddle * 0.98);
			coat_ior = mix(coat_ior, 1.333, puddle);
			float ripple_fade = 1.0 - smoothstep(25.0, 45.0, p_at.distance);
			vec3 ripple_n = vec3(0.0, 1.0, 0.0);
			if (ripple_fade > 0.001 && rain > 0.001) {
				vec2 ripple = own_ripples(xz, own_surface.weather_more.x, rain) * ripple_fade;
				ripple_n = vec3(ripple.x, 1.0, ripple.y) * inversesqrt(dot(ripple, ripple) + 1.0);
			}
			s.normal = normalize(mix(world_n, ripple_n, puddle));
		}
	}

	if (ice_level > 0.001) {
		float ice_patch = own_fbm(xz * 0.24 + vec2(3.7, 19.4));
		float ice_field = clamp(ice_patch * 0.78 + own_noise(xz * 1.45 + vec2(11.3, 5.7)) * 0.22, 0.0, 1.0);
		float slope_w = 1.0;
		if (world_n.y < 0.78) {
			float streak = own_noise(vec2((xz.x + xz.y) * 2.2, p_at.position.y * 0.55));
			slope_w = mix(smoothstep(-0.08, 0.45, world_n.y) * (0.28 + 0.42 * streak), 1.0, smoothstep(0.32, 0.78, world_n.y));
		}
		float ice_str = clamp(ice_level, 0.0, 1.0) * slope_w * shelter;
		float ice = ice_str * smoothstep(0.24, 0.56, ice_field);
		float rime = ice_str * smoothstep(0.14, 0.34, ice_field) * (1.0 - smoothstep(0.36, 0.58, ice_field)) * smoothstep(0.15, 0.75, world_n.y);
		vec4 ice_look = vec4(0.0);
		if (has_textures && ice_str > 0.001) {
			float frost_gate = smoothstep(0.26, 0.74, ice_patch) * smoothstep(0.12, 0.72, world_n.y);
			if (ice > 0.001 || rime > 0.001 || frost_gate > 0.0) {
				vec2 lean = vec2(0.32, 0.24);
				ice_look = own_ice_sample(xz + p_at.position.y * lean, p_at.position_dx.xz + p_at.position_dx.y * lean, p_at.position_dy.xz + p_at.position_dy.y * lean);
				rime = clamp(max(rime * 0.55, ice_str * ice_look.a * frost_gate * 1.15), 0.0, 1.0);
			}
		}
		if (rime > 0.001) {
			s.albedo = mix(s.albedo, mix(s.albedo, vec3(0.84, 0.90, 0.97), 0.64), rime * 0.78);
			s.roughness = mix(s.roughness, has_textures ? max(ice_look.z, 0.72) : 0.38, rime * 0.72);
			coat_weight = max(coat_weight, rime * 0.35);
		}
		if (ice > 0.001) {
			float gloss = smoothstep(0.34, 0.72, ice_field);
			vec3 glaze_tint = mix(vec3(0.76, 0.84, 0.92), vec3(0.86, 0.93, 1.00), gloss);
			s.albedo = mix(s.albedo, s.albedo * glaze_tint, ice * dielectric * 0.68);
			float target_rough = has_textures ? clamp(ice_look.z, 0.025, 0.86) : mix(0.16, 0.028, gloss);
			s.roughness = mix(s.roughness, min(s.roughness, target_rough), ice * 0.92);
			own_index_from_strength(s);
			s.edge_share = mix(s.edge_share, 1.0, ice);
			s.specular_ior = mix(s.specular_ior, 1.31, ice * dielectric * 0.85);
			s.specular_weight = mix(s.specular_weight, 0.96, ice * gloss * 0.75);
			coat_weight = max(coat_weight, ice * mix(0.68, 0.99, gloss) * (1.0 - rime * 0.55));
			coat_ior = mix(coat_ior, 1.31, ice);
			float ice_fade = 1.0 - smoothstep(26.0, 56.0, p_at.distance);
			vec2 bend = vec2(0.0);
			if (ice_fade > 0.0) {
				if (has_textures) {
					bend = ice_look.xy * (0.42 * ice * (0.45 + 0.55 * gloss) * ice_fade);
				} else if (gloss > 0.0) {
					vec2 step_x = xz + vec2(0.09, 0.0);
					vec2 step_z = xz + vec2(0.0, 0.09);
					float h = own_noise(xz * 1.15 + vec2(2.1, 7.4)) * 0.62 + own_noise(xz * 2.85 + vec2(9.3, 1.7)) * 0.38;
					float hx = own_noise(step_x * 1.15 + vec2(2.1, 7.4)) * 0.62 + own_noise(step_x * 2.85 + vec2(9.3, 1.7)) * 0.38;
					float hz = own_noise(step_z * 1.15 + vec2(2.1, 7.4)) * 0.62 + own_noise(step_z * 2.85 + vec2(9.3, 1.7)) * 0.38;
					bend = vec2(hx - h, hz - h) * ((0.048 / 0.09) * ice * gloss * ice_fade);
				}
			}
			vec3 glaze_base = normalize(mix(s.normal, geo_n, smoothstep(0.38, 0.78, dry_rough) * dielectric * 0.80));
			vec3 glaze_n = normalize(glaze_base + vec3(bend.x, 0.0, bend.y));
			s.normal = normalize(mix(s.normal, glaze_n, clamp(ice * gloss * 0.78, 0.0, 0.78) * 0.42));
		}
	}

	if (snow_depth > 0.001 && world_n.y >= 0.42 && shelter > 0.001) {
		vec3 drift = own_snow_drift(xz);
		vec4 snow_look = vec4(0.0);
		float height = drift.x;
		if (has_textures) {
			snow_look = own_snow_sample(xz, p_at.position_dx.xz, p_at.position_dy.xz);
			height = mix(height, snow_look.z, 0.72);
		}
		float snow = smoothstep(0.06, 0.44, clamp(snow_depth, 0.0, 1.0) * (0.58 + 0.84 * height)) * smoothstep(0.56, 0.90, world_n.y + (height - 0.5) * 0.36) * shelter;
		if (snow > 0.001) {
			float drift_fade = 1.0 - smoothstep(42.0, 96.0, p_at.distance);
			if (drift_fade > 0.01) {
				vec2 bend = has_textures ? -drift.yz * 0.32 + snow_look.xy * 0.58 : -drift.yz * 0.62;
				s.normal = normalize(mix(s.normal, normalize(vec3(bend.x, 1.0, bend.y)), snow * 0.82 * drift_fade));
			}
			float crest = smoothstep(0.20, 0.80, height);
			float glitter = own_snow_glitter(xz, p_at.view, p_at.distance);
			s.albedo = mix(s.albedo, mix(vec3(0.68, 0.77, 0.88), vec3(0.93, 0.96, 0.99), crest) + vec3(0.22, 0.25, 0.30) * (glitter * (0.45 + 0.55 * crest)), snow);
			s.metallic = mix(s.metallic, 0.0, snow);
			s.roughness = mix(s.roughness, mix(has_textures ? clamp(snow_look.w, 0.38, 0.92) : mix(0.86, 0.74, crest), 0.08, glitter), snow);
			own_index_from_strength(s);
			s.edge_share = mix(s.edge_share, 1.0, snow);
			s.specular_ior = mix(s.specular_ior, 1.31, snow);
			s.specular_weight = mix(s.specular_weight, mix(0.32, 1.0, glitter), snow);
			coat_weight = mix(coat_weight, glitter * 0.85, snow);
		}
	}

	if (coat_weight > 0.0 && s.specular_ior >= 0.0001) {
		s.specular_ior = mix(s.specular_ior, max(s.specular_ior, coat_ior) / min(s.specular_ior, coat_ior), coat_weight);
	}
}
