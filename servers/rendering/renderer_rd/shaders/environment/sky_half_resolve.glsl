#[vertex]

#version 450

#VERSION_DEFINES

layout(location = 0) out vec2 uv_interp;

void main() {
	vec2 base_arr[3] = vec2[](vec2(-1.0, -3.0), vec2(-1.0, 1.0), vec2(3.0, 1.0));
	uv_interp = base_arr[gl_VertexIndex];
	gl_Position = vec4(uv_interp, 0.0, 1.0);
}

#[fragment]

#version 450

#VERSION_DEFINES

layout(location = 0) in vec2 uv_interp;
layout(location = 0) out vec4 frag_color;

layout(set = 0, binding = 0) uniform sampler2D tile_tex;
layout(set = 0, binding = 1) uniform sampler2D history_tex;
layout(set = 0, binding = 2) uniform sampler2D source_depth;
layout(set = 0, binding = 3) uniform sampler2D tile_depth;

layout(push_constant, std430) uniform Params {
	mat3 rel_rot;
	vec4 cur_proj;
	vec4 prev_proj;
	vec2 inv_half_size;
	vec2 inv_tile_size;
	uint flags;
	float lum_ratio;
	uint pad0;
	uint pad1;
}
params;

void main() {
	ivec2 hpx = ivec2(gl_FragCoord.xy);
	ivec2 tpx = hpx >> 2;
	if (texelFetch(tile_depth, tpx, 0).r > 0.0) {
		frag_color = vec4(0.0, 0.0, 0.0, -1.0);
		return;
	}
	vec2 inv_sz = 1.0 / vec2(textureSize(source_depth, 0));
	vec2 base = vec2(hpx * 2);
	float min_d = 1.0;
	for (int dy = -2; dy <= 2; dy += 2) {
		float v = clamp((base.y + float(dy) + 1.0) * inv_sz.y, inv_sz.y, 1.0 - inv_sz.y);
		for (int dx = -2; dx <= 2; dx += 2) {
			float u = clamp((base.x + float(dx) + 1.0) * inv_sz.x, inv_sz.x, 1.0 - inv_sz.x);
			vec4 g = textureGather(source_depth, vec2(u, v), 0);
			min_d = min(min_d, min(min(g.x, g.y), min(g.z, g.w)));
			if (min_d <= 0.0) {
				break;
			}
		}
		if (min_d <= 0.0) {
			break;
		}
	}
	if (min_d > 0.0) {
		frag_color = vec4(0.0, 0.0, 0.0, -1.0);
		return;
	}

	uint tx = (params.flags >> 1u) & 3u;
	uint ty = (params.flags >> 3u) & 3u;
	if ((uint(hpx.x) & 3u) == tx && (uint(hpx.y) & 3u) == ty) {
		frag_color = texelFetch(tile_tex, tpx, 0);
		return;
	}

	if ((params.flags & 1u) != 0u) {
		vec3 cur_dir = vec3((uv_interp.x + params.cur_proj.x) / params.cur_proj.y, (uv_interp.y + params.cur_proj.z) / params.cur_proj.w, -1.0);
		vec3 prev_dir = params.rel_rot * cur_dir;
		if (prev_dir.z < -1e-4) {
			vec2 pp = prev_dir.xy / (-prev_dir.z);
			vec2 prev_ndc = vec2(pp.x * params.prev_proj.y - params.prev_proj.x, pp.y * params.prev_proj.w - params.prev_proj.z);
			vec2 prev_uv = prev_ndc * 0.5 + 0.5;
			vec2 margin = params.inv_half_size * 0.5;
			if (all(greaterThanEqual(prev_uv, margin)) && all(lessThanEqual(prev_uv, vec2(1.0) - margin))) {
				vec4 ga = textureGather(history_tex, prev_uv, 3);
				if (min(min(ga.x, ga.y), min(ga.z, ga.w)) >= -0.5) {
					vec4 hist = textureLod(history_tex, prev_uv, 0.0);
					hist.rgb *= params.lum_ratio;
					frag_color = hist;
					return;
				}
			}
		}
	}

	vec2 tile_uv = ((vec2(hpx) - vec2(float(tx), float(ty))) * 0.25 + 0.5) * params.inv_tile_size;
	vec4 tga = textureGather(tile_tex, tile_uv, 3);
	if (min(min(tga.x, tga.y), min(tga.z, tga.w)) >= -0.5) {
		frag_color = textureLod(tile_tex, tile_uv, 0.0);
	} else {
		frag_color = texelFetch(tile_tex, tpx, 0);
	}
}
