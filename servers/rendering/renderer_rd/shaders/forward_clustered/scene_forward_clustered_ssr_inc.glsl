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
	if (depth <= 0.0) {
		r_z = 0.0;
		return false;
	}
	vec2 ndc = p_uv * 2.0 - 1.0;
	float vz = p_inv_projection[0].z * ndc.x + p_inv_projection[1].z * ndc.y + p_inv_projection[2].z * depth + p_inv_projection[3].z;
	float vw = p_inv_projection[0].w * ndc.x + p_inv_projection[1].w * ndc.y + p_inv_projection[2].w * depth + p_inv_projection[3].w;
	r_z = vz / vw;
	return true;
}

vec3 transparent_ssr_clip_to_uv(vec4 p_c) {
	if (p_c.w <= 1e-6) {
		return vec3(-1.0, -1.0, 0.0);
	}
	return vec3(p_c.xy * (0.5 / p_c.w) + 0.5, p_c.w);
}

bool transparent_ssr_is_hit_uv(vec2 p_uv, float p_z, float p_step, mat4 p_inv_projection) {
	float scene_z;
	if (!transparent_ssr_scene_z(p_uv, p_inv_projection, scene_z)) {
		return false;
	}
	float delta = scene_z - p_z;
	return delta > max(0.01, -p_z * 0.001) && delta < max(0.25, p_step) - p_z * 0.02;
}

vec4 transparent_ssr_trace(vec3 p_vertex, vec3 p_normal, vec3 p_view, float p_roughness, mat4 p_projection, mat4 p_inv_projection, vec2 p_pixel_size, float p_frame) {
	const int steps = 32;
	const float inv_steps = 1.0 / float(steps);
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
	vec4 clip_origin = p_projection * vec4(origin, 1.0);
	vec4 clip_dir = p_projection * vec4(dir, 0.0);
	float abs_dir_z = abs(dir.z);
	float jitter = dithered_instance_fade_noise(gl_FragCoord.xy + vec2(5.588238) * p_frame);
	float t_scale = ray_length * (inv_steps * inv_steps);
	float prev_t = 0.0;
	float hit_t = -1.0;
	for (int i = 0; i < steps; i++) {
		float s = float(i) + jitter;
		float t = t_scale * (s * s);
		vec2 uv = transparent_ssr_clip_to_uv(clip_origin + clip_dir * t).xy;
		if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) {
			break;
		}
		if (transparent_ssr_is_hit_uv(uv, origin.z + dir.z * t, abs_dir_z * (t - prev_t), p_inv_projection)) {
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
	float hit_step = abs_dir_z * (hit_t - prev_t);
	for (int i = 0; i < refine_steps; i++) {
		float mid = 0.5 * (lo + hi);
		vec2 mid_uv = transparent_ssr_clip_to_uv(clip_origin + clip_dir * mid).xy;
		if (transparent_ssr_is_hit_uv(mid_uv, origin.z + dir.z * mid, hit_step, p_inv_projection)) {
			hi = mid;
		} else {
			lo = mid;
		}
	}
	vec3 hit_clip = transparent_ssr_clip_to_uv(clip_origin + clip_dir * hi);
	vec2 hit_uv = hit_clip.xy;
	vec2 edge = smoothstep(vec2(0.0), vec2(0.08), hit_uv) * smoothstep(vec2(0.0), vec2(0.08), vec2(1.0) - hit_uv);
	float fade = edge.x * edge.y;
	fade *= 1.0 - smoothstep(0.75 * max_distance, max_distance, hi);
	fade *= 1.0 - smoothstep(0.25, 0.75, dir.z);
	if (fade <= 0.0) {
		return vec4(0.0);
	}
	float cone_px = p_roughness * p_roughness * hi * abs(p_projection[1][1]) / (max(hit_clip.z, 1e-3) * p_pixel_size.y);
	vec3 color = TRANSPARENT_SSR_COLOR(hit_uv, log2(max(cone_px, 1.0)));
	return vec4(color * fade, fade);
}
