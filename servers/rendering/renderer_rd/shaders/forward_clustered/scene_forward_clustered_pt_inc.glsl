vec4 pt_pack_reflection_source(vec3 p_albedo, float p_metallic, float p_specular, float p_fog_a, float p_backlight_luma, uint p_flags) {
	float pt_fgr = ((p_flags & SCENE_DATA_FLAGS_PT_UNIFIED_DIRECT) != 0u) ? clamp(p_fog_a, 0.0, 1.0) : 1.0;
	float pt_bl = ((p_flags & SCENE_DATA_FLAGS_PT_UNIFIED_DIRECT) != 0u) ? clamp(p_backlight_luma, 0.0, 1.0) : 0.0;
	vec3 pt_alb = clamp(p_albedo, vec3(0.0), vec3(1.0));
	vec3 pt_f0 = mix(vec3(0.16 * p_specular * p_specular), pt_alb, clamp(p_metallic, 0.0, 1.0));
	return vec4(clamp(pt_f0, vec3(0.0), vec3(1.0)), floor(pt_fgr * 63.0 + 0.5) + floor(pt_bl * 31.0 + 0.5) * 64.0);
}

vec3 pt_alpha_decal_shade(vec3 p_frag, vec3 p_emission, vec3 p_albedo, vec3 p_bg, vec4 p_fog, float p_perp_dist) {
	if (p_perp_dist < 0.12) {
		vec3 bg_unfogged = max((p_bg - p_fog.rgb) / max(p_fog.a, 1e-3), vec3(0.0));
		float bg_luma = dot(bg_unfogged, vec3(0.2126, 0.7152, 0.0722));
		vec3 lit = max(p_frag - p_emission, vec3(0.0));
		float lit_luma = dot(lit, vec3(0.2126, 0.7152, 0.0722));
		float alb_max = clamp(max(p_albedo.r, max(p_albedo.g, p_albedo.b)), 0.05, 1.0);
		float cap_luma = max(bg_luma * (alb_max / 0.25), 1e-4);
		if (lit_luma > cap_luma) {
			float fade = smoothstep(0.12, 0.08, p_perp_dist);
			p_frag = p_emission + lit * mix(1.0, cap_luma / lit_luma, fade);
		}
		if (p_perp_dist < 0.035) {
			p_frag = max(p_frag, bg_unfogged * clamp(max(p_albedo.r, max(p_albedo.g, p_albedo.b)) * 2.0, 0.0, 1.0));
		}
	}
	return p_frag;
}
