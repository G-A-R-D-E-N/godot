#[vertex]

#version 450

#VERSION_DEFINES

void main() {
	vec2 base_arr[3] = vec2[](vec2(-1.0, -3.0), vec2(-1.0, 1.0), vec2(3.0, 1.0));
	gl_Position = vec4(base_arr[gl_VertexIndex], 0.0, 1.0);
}

#[fragment]

#version 450

#VERSION_DEFINES

layout(set = 0, binding = 0) uniform sampler2D source_depth;

void main() {
	vec2 inv_sz = 1.0 / vec2(textureSize(source_depth, 0));
	vec2 base = floor(gl_FragCoord.xy) * 8.0;
	float min_d = 1.0;
	for (int dy = -2; dy <= 8; dy += 2) {
		float v = clamp((base.y + float(dy) + 1.0) * inv_sz.y, inv_sz.y, 1.0 - inv_sz.y);
		for (int dx = -2; dx <= 8; dx += 2) {
			float u = clamp((base.x + float(dx) + 1.0) * inv_sz.x, inv_sz.x, 1.0 - inv_sz.x);
			vec4 g = textureGather(source_depth, vec2(u, v), 0);
			min_d = min(min_d, min(min(g.x, g.y), min(g.z, g.w)));
			if (min_d <= 0.0) {
				gl_FragDepth = 0.0;
				return;
			}
		}
	}
	gl_FragDepth = min_d;
}
