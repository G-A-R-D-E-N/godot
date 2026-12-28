#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	uint row_groups;
	uint pad;
}
params;

layout(set = 0, binding = 0) uniform sampler2D source_image;
#ifdef WITH_SPECULAR
layout(set = 0, binding = 1) uniform sampler2D source_specular;
#endif

layout(set = 1, binding = 0, std430) restrict buffer Tiles {
	uint count;
	uint data[];
}
tiles;

layout(set = 1, binding = 1, std430) restrict buffer Groups {
	uint x;
	uint y;
	uint z;
	uint pad;
}
groups;

const int TILE_SIZE = 8;

void main() {
	ivec2 tile = ivec2(gl_GlobalInvocationID.xy);
	ivec2 from = tile * TILE_SIZE;
	if (any(greaterThanEqual(from, params.screen_size))) {
		return;
	}

	ivec2 last = params.screen_size - 1;
	bool touched = false;
	for (int y = -1; y <= TILE_SIZE && !touched; y++) {
		int cy = clamp(from.y + y, 0, last.y);
		for (int x = -1; x <= TILE_SIZE; x++) {
			vec4 color = texelFetch(source_image, ivec2(clamp(from.x + x, 0, last.x), cy), 0);
			bool clean = color.a == 0.0 && all(greaterThanEqual(color.rgb, vec3(0.0))) && all(lessThanEqual(color.rgb, vec3(65000.0)));
			if (!clean) {
				touched = true;
				break;
			}
		}
	}

#ifdef WITH_SPECULAR
	if (!touched) {
		vec2 pixel_size = 1.0 / vec2(params.screen_size);
		for (int y = 1; y < TILE_SIZE && !touched; y += 2) {
			float uy = float(from.y + y) * pixel_size.y;
			for (int x = 1; x < TILE_SIZE; x += 2) {
				if (any(notEqual(textureLod(source_specular, vec2(float(from.x + x) * pixel_size.x, uy), 0.0), vec4(0.0)))) {
					touched = true;
					break;
				}
			}
		}
	}
#endif

	if (touched) {
		uint index = atomicAdd(tiles.count, 1);
		tiles.data[index] = uint(tile.x) | (uint(tile.y) << 16);
		atomicMax(groups.x, min(index + 1, params.row_groups));
		atomicMax(groups.y, index / params.row_groups + 1);
	}
}
