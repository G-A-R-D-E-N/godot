#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

layout(push_constant, std430) uniform Params {
	uint offset;
	uint count;
	uint pad0;
	uint pad1;
}
params;

layout(set = 0, binding = 0, std430) restrict readonly buffer GatherTable {
	uvec2 data[];
}
gather_table;

layout(set = 0, binding = 1, std430) restrict readonly buffer DeformedVertices {
	uint data[];
}
deformed;

layout(set = 0, binding = 2, std430) restrict writeonly buffer Soup {
	float data[];
}
soup;

void main() {
	uint index = gl_GlobalInvocationID.x;
	if (index >= params.count) {
		return;
	}
	uvec2 entry = gather_table.data[params.offset + index];
	uint source = entry.y * 3u;
	uint target = entry.x * 3u;
	soup.data[target + 0u] = uintBitsToFloat(deformed.data[source + 0u]);
	soup.data[target + 1u] = uintBitsToFloat(deformed.data[source + 1u]);
	soup.data[target + 2u] = uintBitsToFloat(deformed.data[source + 2u]);
}
