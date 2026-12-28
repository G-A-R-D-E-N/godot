vec2 derive_motion_vector(vec2 uv, float depth, mat4 reprojection_matrix) {
	vec2 p_xy = uv * 2.0f - 1.0f;
	float p_z = depth * 2.0f - 1.0f;
	float prev_w = reprojection_matrix[0].w * p_xy.x + reprojection_matrix[1].w * p_xy.y + reprojection_matrix[2].w * p_z + reprojection_matrix[3].w;
	if (!(prev_w > 1e-6f) || (floatBitsToUint(prev_w) & 0x7F800000u) == 0x7F800000u) {
		return vec2(2.0f);
	}
	vec2 prev_xy = reprojection_matrix[0].xy * p_xy.x + reprojection_matrix[1].xy * p_xy.y + reprojection_matrix[2].xy * p_z + reprojection_matrix[3].xy;
	vec2 mv = 0.5f + (prev_xy / prev_w) * 0.5f - uv;
	if (any(equal(floatBitsToUint(mv) & uvec2(0x7F800000u), uvec2(0x7F800000u)))) {
		return vec2(2.0f);
	}
	return mv;
}

#define FFX_FSR2_OPTION_GODOT_DERIVE_INVALID_MOTION_VECTORS_FUNCTION(i, j, k) derive_motion_vector(i, j, k)
