#ifdef ALPHA_HASH_USED

float hash_2d(vec2 p) {
	return fract(1.0e4 * sin(17.0 * p.x + 0.1 * p.y) *
			(0.1 + abs(sin(13.0 * p.y + p.x))));
}

float hash_3d(vec3 p) {
	return hash_2d(vec2(hash_2d(p.xy), p.z));
}

half compute_alpha_hash_threshold(vec3 pos, float hash_scale) {
	vec3 dx = dFdx(pos);
	vec3 dy = dFdy(pos);

	float delta_max_sq = max(dot(dx, dx), dot(dy, dy));
	float pix_scale = inversesqrt(delta_max_sq) / hash_scale;
	float log_scale = log2(pix_scale);

	float pix_scale_lo = exp2(floor(log_scale));
	vec2 pix_scales = vec2(pix_scale_lo, pix_scale_lo * 2.0);

	vec2 a_thresh = vec2(hash_3d(floor(pix_scales.x * pos.xyz)),
			hash_3d(floor(pix_scales.y * pos.xyz)));

	float lerp_factor = fract(log_scale);

	float a_interp = mix(a_thresh.x, a_thresh.y, lerp_factor);

	float min_lerp = min(lerp_factor, 1.0 - lerp_factor);

	float alpha_hash_threshold;
	if (a_interp < min_lerp) {
		alpha_hash_threshold = a_interp * a_interp / (2.0 * min_lerp * (1.0 - min_lerp));
	} else if (a_interp < (1.0 - min_lerp)) {
		alpha_hash_threshold = (a_interp - 0.5 * min_lerp) / (1.0 - min_lerp);
	} else {
		float inv_a = 1.0 - a_interp;
		alpha_hash_threshold = 1.0 - (inv_a * inv_a) / (2.0 * min_lerp * (1.0 - min_lerp));
	}

	return half(clamp(alpha_hash_threshold, 0.00001, 1.0));
}

#endif // ALPHA_HASH_USED

#ifdef ALPHA_ANTIALIASING_EDGE_USED

half calc_mip_level(vec2 texture_coord) {
	vec2 dx = dFdx(texture_coord);
	vec2 dy = dFdy(texture_coord);
	float delta_max_sqr = max(dot(dx, dx), dot(dy, dy));
	return max(half(0.0), half(0.5) * half(log2(delta_max_sqr)));
}

half compute_alpha_antialiasing_edge(half input_alpha, vec2 texture_coord, half alpha_edge) {
	input_alpha *= half(1.0) + calc_mip_level(texture_coord) * half(0.25);
	input_alpha = (input_alpha - alpha_edge) / max(fwidth(input_alpha), half(0.0001)) + half(0.5);
	return clamp(input_alpha, half(0.0), half(1.0));
}

#endif // ALPHA_ANTIALIASING_USED
