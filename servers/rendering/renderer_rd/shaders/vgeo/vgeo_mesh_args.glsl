#[compute]

#version 450

#VERSION_DEFINES

#include "vgeo_visbuf_inc.glsl"

layout(local_size_x = 1, local_size_y = 1, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) readonly buffer DrawListsBuffer {
	uvec4 ends;
	HwIndirectDrawCmd draws[2 * VGEO_DRAW_LISTS];
} draw_lists;

layout(set = 0, binding = 1, std430) writeonly buffer MeshDrawArgsBuffer {
	uvec4 args[8];
} mesh_draws;

layout(push_constant, std430) uniform Params {
	uint look;
	uint pad0;
	uint pad1;
	uint pad2;
} params;

void main() {
	for (uint kind = 0u; kind < 4u; kind++) {
		uint first_list = params.look * VGEO_DRAW_LISTS + kind * VGEO_DRAW_SIZE_CLASSES;
		uint last_list = first_list + VGEO_DRAW_SIZE_CLASSES - 1u;
		uint count = draw_lists.draws[last_list].first_instance + draw_lists.draws[last_list].instance_count - draw_lists.draws[first_list].first_instance;
		mesh_draws.args[params.look * 4u + kind] = uvec4(count > 0u ? 64u : 0u, (count + 63u) / 64u, 1u, 0u);
	}
}
