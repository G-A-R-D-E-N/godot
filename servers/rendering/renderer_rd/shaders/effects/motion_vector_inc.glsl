vec2 derive_motion_vector(vec2 uv, float depth, mat4 reprojection_matrix) {
	vec4 previous_pos_ndc = reprojection_matrix * vec4(uv * 2.0f - 1.0f, depth * 2.0f - 1.0f, 1.0f);
	if (!(previous_pos_ndc.w > 1e-6f) || isinf(previous_pos_ndc.w)) {
		return vec2(2.0f);
	}
	vec2 mv = previous_pos_ndc.xy * (0.5f / previous_pos_ndc.w) + (0.5f - uv);
	if (any(isnan(mv)) || any(isinf(mv))) {
		return vec2(2.0f);
	}
	return mv;
}

#define FFX_FSR2_OPTION_GODOT_DERIVE_INVALID_MOTION_VECTORS_FUNCTION(i, j, k) derive_motion_vector(i, j, k)
