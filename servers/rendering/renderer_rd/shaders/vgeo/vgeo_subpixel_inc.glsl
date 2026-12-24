#define VGEO_SUBPIXEL_LIMIT 4194304.0

vec2 vgeo_get_subpixels(vec4 p_clip, vec2 p_half_viewport) {
	precise vec2 ndc = p_clip.xy / p_clip.w;
	precise vec2 pixel = ndc * p_half_viewport + p_half_viewport;
	precise vec2 subpixels = roundEven(pixel * VGEO_VISBUF_SUBPIXEL_SCALE);
	return subpixels;
}

vec4 vgeo_snap_clip(vec4 p_clip, vec2 p_half_viewport) {
	if (p_clip.w <= 0.0) {
		return p_clip;
	}
	vec2 subpixels = vgeo_get_subpixels(p_clip, p_half_viewport);
	if (!all(lessThan(abs(subpixels), vec2(VGEO_SUBPIXEL_LIMIT)))) {
		return p_clip;
	}
	precise vec2 ndc = (subpixels / VGEO_VISBUF_SUBPIXEL_SCALE - p_half_viewport) / p_half_viewport;
	precise vec2 snapped = ndc * p_clip.w;
	return vec4(snapped, p_clip.zw);
}
