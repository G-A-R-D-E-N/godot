#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D depth_ranges;

layout(set = 0, binding = 1, std430) restrict writeonly buffer SeenDepthBuffer {
	uvec4 ticket;
	vec2 cells[];
} seen;

layout(push_constant, std430) uniform Params {
	ivec2 cells;
	int mip;
	uint ticket;
	vec2 ray_scale;
	vec2 ray_offset;
	vec2 size;
	float depth_scale;
	float depth_offset;
} params;

void main() {
	ivec2 cell = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(cell, params.cells))) {
		return;
	}
	if (cell == ivec2(0)) {
		seen.ticket = uvec4(params.ticket, 0u, 0u, 0u);
	}
	vec2 range = texelFetch(depth_ranges, cell, params.mip).xy;
	if (range.x <= 0.0 && range.y <= 0.0) {
		seen.cells[cell.y * params.cells.x + cell.x] = vec2(1e30);
		return;
	}
	vec2 low_pixel = vec2(cell << params.mip);
	vec2 high_pixel = mix(vec2((cell + ivec2(1)) << params.mip), params.size, equal(cell, params.cells - ivec2(1)));
	vec2 a = (low_pixel - params.ray_offset) * params.ray_scale;
	vec2 b = (high_pixel - params.ray_offset) * params.ray_scale;
	float farthest = 1e30;
	if (range.y > 0.0) {
		vec2 widest = max(abs(a), abs(b));
		farthest = (params.depth_scale / max(range.y + params.depth_offset, 1e-30)) * sqrt(dot(widest, widest) + 1.0);
	}
	float nearest = 1e30;
	if (range.x > 0.0) {
		vec2 narrowest = mix(min(abs(a), abs(b)), vec2(0.0), lessThan(a * b, vec2(0.0)));
		nearest = (params.depth_scale / max(range.x + params.depth_offset, 1e-30)) * sqrt(dot(narrowest, narrowest) + 1.0);
	}
	seen.cells[cell.y * params.cells.x + cell.x] = vec2(farthest, nearest);
}
