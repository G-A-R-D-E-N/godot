#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 1, local_size_y = 1, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) readonly buffer CountersBuffer {
	uint draws[4];
} counters;

layout(set = 0, binding = 1, std430) writeonly buffer MeshDrawArgsBuffer {
	uvec4 args[4];
} mesh_draws;

layout(push_constant, std430) uniform Params {
	uint look;
	uint pad0;
	uint pad1;
	uint pad2;
} params;

void main() {
	for (uint pass = 0u; pass < 2u; pass++) {
		uint list = params.look + pass * 2u;
		uint count = counters.draws[list];
		mesh_draws.args[list] = uvec4(count > 0u ? 64u : 0u, (count + 63u) / 64u, 1u, 0u);
	}
}
