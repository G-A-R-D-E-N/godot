#[vertex]

#version 450

#VERSION_DEFINES

#include "vgeo_visbuf_inc.glsl"

#include "vgeo_shadow_inc.glsl"

layout(set = 0, binding = 0, std430) readonly buffer ClustersBuffer {
	VisbufClusterRef items[];
} clusters;

layout(set = 0, binding = 1, std430) readonly buffer MeshletDescBuffer {
	StoredMeshlet items[];
} meshlets;

layout(set = 0, binding = 2, std430) readonly buffer PlacementsBuffer {
	VisbufPlacement items[];
} placements;

layout(set = 0, binding = 3, std430) readonly buffer ResidentVertexBuffer {
	StoredVertex items[];
} vertices;

layout(set = 0, binding = 4, std430) readonly buffer PackedTrianglesBuffer {
	uint words[];
} triangles;

layout(set = 0, binding = 5, std430) readonly buffer RoundsBuffer {
	ShadowRound items[];
} rounds;

layout(push_constant, std430) uniform Params {
	uint round_index;
	float texture_bias;
	uint pad0;
	uint pad1;
} params;

#ifdef USE_CUT_OUT
layout(location = 0) flat out uint v_material_id;
layout(location = 1) out vec3 v_uv_alpha;
#endif

void main() {
	uint vidx = uint(gl_VertexIndex);
	uint raw_triangle = (vidx * 43691u) >> 17u;
	uint corner = vidx - raw_triangle * 3u;
	VisbufClusterRef cref = clusters.items[gl_InstanceIndex];
	MeshletDesc meshlet = vgeo_load_meshlet(meshlets.items[cref.meshlet_index]);
	VisbufPlacement placement = placements.items[cref.placement_index];
	uint flags = rounds.items[params.round_index].flags;

	bool back_copy = raw_triangle >= meshlet.triangle_count;
	uint triangle_index = back_copy ? (raw_triangle - meshlet.triangle_count) : raw_triangle;
	bool flip_winding = (back_copy != vgeo_is_mirrored(placement)) != ((flags & VGEO_SHADOW_FLIP_WINDING) != 0u);
	if (flip_winding && corner > 0u) {
		corner = 3u - corner;
	}

	uint local_vertex = vgeo_load_corner(triangles.words, meshlet, triangle_index, corner);
	uint vertex_place = vgeo_find_vertex(triangles.words, meshlet, local_vertex);
	PackedVertex vertex = vgeo_load_vertex(vertices.items, vertex_place, meshlet);
	gl_Position = vgeo_project_vertex(placement, rounds.items[params.round_index].view, vgeo_unpack_position(vertex, meshlet), 1.0);
	if ((flags & VGEO_SHADOW_PANCAKE) != 0u) {
		gl_Position.z = min(gl_Position.z, 0.9999);
	}
#ifdef USE_CUT_OUT
	v_material_id = cref.material_id;
	v_uv_alpha = vec3(vgeo_unpack_uv(vertex, meshlet), vgeo_get_vertex_alpha(vertex.color_rgba8));
#endif
}

#[fragment]

#version 450

#VERSION_DEFINES

#ifndef USE_CUT_OUT
layout(early_fragment_tests) in;

void main() {
}
#else
#extension GL_EXT_nonuniform_qualifier : require

#include "vgeo_visbuf_inc.glsl"

layout(location = 0) flat in uint v_material_id;
layout(location = 1) in vec3 v_uv_alpha;

layout(set = 0, binding = 6, std430) readonly buffer MaterialTableBuffer {
	VisbufMaterialDesc items[];
} materials;

layout(push_constant, std430) uniform Params {
	uint round_index;
	float texture_bias;
	uint pad0;
	uint pad1;
} params;

layout(set = 1, binding = 0) uniform sampler linear_repeat_sampler;
layout(set = 1, binding = 1) uniform texture2D bindless_textures[VGEO_MAX_TEXTURES];

void main() {
	uint mat_flags = materials.items[v_material_id].flags;
	uint mat_extra_flags = materials.items[v_material_id].extra_flags;
	float alpha = float((mat_flags >> 16u) & 0xFFu) * (1.0 / 255.0);
	if ((mat_extra_flags & VGEO_MATERIAL_VERTEX_ALPHA) != 0u) {
		alpha *= v_uv_alpha.z;
	}
	if ((mat_flags & 1u) != 0u) {
		uint texture_index = materials.items[v_material_id].albedo_tex_index;
		if (texture_index < uint(VGEO_MAX_TEXTURES)) {
			vec4 uv_scale_offset = materials.items[v_material_id].uv_scale_offset;
			vec2 uv = v_uv_alpha.xy * uv_scale_offset.xy + uv_scale_offset.zw;
			if ((mat_extra_flags & 16u) != 0u) {
				vec2 texture_size = vec2(textureSize(sampler2D(bindless_textures[nonuniformEXT(texture_index)], linear_repeat_sampler), 0));
				vec2 step_x = dFdx(uv) * texture_size;
				vec2 step_y = dFdy(uv) * texture_size;
				float lod = 0.5 * log2(max(max(dot(step_x, step_x), dot(step_y, step_y)), 1e-8));
				alpha *= textureLod(sampler2D(bindless_textures[nonuniformEXT(texture_index)], linear_repeat_sampler), uv, lod + params.texture_bias).a;
			} else {
				alpha *= texture(sampler2D(bindless_textures[nonuniformEXT(texture_index)], linear_repeat_sampler), uv, params.texture_bias).a;
			}
		}
	}
	if (alpha < float((mat_flags >> 8u) & 0xFFu) * (1.0 / 255.0)) {
		discard;
	}
}
#endif
