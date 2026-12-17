float dithered_instance_fade_noise(vec2 p) {
	return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

#ifdef USE_MULTIVIEW
#define TRANSPARENT_SSR_DEPTH(m_uv) textureLod(sampler2DArray(depth_buffer, SAMPLER_NEAREST_CLAMP), vec3(m_uv, ViewIndex), 0.0).r
#define TRANSPARENT_SSR_COLOR(m_uv, m_lod) textureLod(sampler2DArray(color_buffer, SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP), vec3(m_uv, ViewIndex), m_lod).rgb
#else
#define TRANSPARENT_SSR_DEPTH(m_uv) textureLod(sampler2D(depth_buffer, SAMPLER_NEAREST_CLAMP), m_uv, 0.0).r
#define TRANSPARENT_SSR_COLOR(m_uv, m_lod) textureLod(sampler2D(color_buffer, SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP), m_uv, m_lod).rgb
#endif

bool transparent_ssr_scene_z(vec2 p_uv, mat4 p_inv_projection, out float r_z) {
	float depth = TRANSPARENT_SSR_DEPTH(p_uv);
	vec4 v = p_inv_projection * vec4(p_uv * 2.0 - 1.0, depth, 1.0);
	r_z = v.z / v.w;
	return depth > 0.0;
}

vec3 transparent_ssr_project(vec3 p_view, mat4 p_projection) {
	vec4 c = p_projection * vec4(p_view, 1.0);
	if (c.w <= 1e-6) {
		return vec3(-1.0, -1.0, 0.0);
	}
	return vec3(c.xy / c.w * 0.5 + 0.5, c.w);
}

bool transparent_ssr_is_hit(vec3 p_point, float p_step, mat4 p_projection, mat4 p_inv_projection) {
	vec3 s = transparent_ssr_project(p_point, p_projection);
	float scene_z;
	if (!transparent_ssr_scene_z(s.xy, p_inv_projection, scene_z)) {
		return false;
	}
	float delta = scene_z - p_point.z;
	return delta > max(0.01, -p_point.z * 0.001) && delta < max(0.25, p_step) - p_point.z * 0.02;
}

vec4 transparent_ssr_trace(vec3 p_vertex, vec3 p_normal, vec3 p_view, float p_roughness, mat4 p_projection, mat4 p_inv_projection, vec2 p_pixel_size, float p_frame) {
	const int steps = 32;
	const int refine_steps = 4;
	const float max_distance = 64.0;
	vec3 dir = reflect(-p_view, p_normal);
	if (dir.z >= 0.75) {
		return vec4(0.0);
	}
	vec3 origin = p_vertex + p_normal * max(0.02, -p_vertex.z * 0.002);
	float ray_length = max_distance;
	if (dir.z > 1e-4) {
		ray_length = min(ray_length, max(-0.1 - origin.z, 0.0) / dir.z);
	}
	if (ray_length <= 0.0) {
		return vec4(0.0);
	}
	float jitter = dithered_instance_fade_noise(gl_FragCoord.xy + vec2(5.588238) * p_frame);
	float prev_t = 0.0;
	float hit_t = -1.0;
	for (int i = 0; i < steps; i++) {
		float f = (float(i) + jitter) / float(steps);
		float t = ray_length * f * f;
		vec3 p = origin + dir * t;
		vec2 uv = transparent_ssr_project(p, p_projection).xy;
		if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) {
			break;
		}
		if (transparent_ssr_is_hit(p, abs(dir.z) * (t - prev_t), p_projection, p_inv_projection)) {
			hit_t = t;
			break;
		}
		prev_t = t;
	}
	if (hit_t < 0.0) {
		return vec4(0.0);
	}
	float lo = prev_t;
	float hi = hit_t;
	float hit_step = abs(dir.z) * (hit_t - prev_t);
	for (int i = 0; i < refine_steps; i++) {
		float mid = 0.5 * (lo + hi);
		if (transparent_ssr_is_hit(origin + dir * mid, hit_step, p_projection, p_inv_projection)) {
			hi = mid;
		} else {
			lo = mid;
		}
	}
	vec3 hit_clip = transparent_ssr_project(origin + dir * hi, p_projection);
	vec2 hit_uv = hit_clip.xy;
	vec2 edge = smoothstep(vec2(0.0), vec2(0.08), hit_uv) * smoothstep(vec2(0.0), vec2(0.08), vec2(1.0) - hit_uv);
	float fade = edge.x * edge.y;
	fade *= 1.0 - smoothstep(0.75 * max_distance, max_distance, hi);
	fade *= 1.0 - smoothstep(0.25, 0.75, dir.z);
	float cone_px = 2.0 * p_roughness * p_roughness * hi * abs(p_projection[1][1]) * 0.5 / (max(hit_clip.z, 1e-3) * p_pixel_size.y);
	vec3 color = TRANSPARENT_SSR_COLOR(hit_uv, log2(max(cone_px, 1.0)));
	return vec4(color * fade, fade);
}
