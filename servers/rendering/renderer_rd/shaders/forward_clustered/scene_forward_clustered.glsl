#[vertex]

#version 450

#VERSION_DEFINES

/* Include half precision types. */
#include "../half_inc.glsl"
#include "scene_forward_clustered_inc.glsl"

#define SHADER_IS_SRGB false
#define SHADER_SPACE_FAR 0.0

#ifdef USE_MULTIVIEW
#define OUTPUT_IS_MULTIVIEW true
#else
#define OUTPUT_IS_MULTIVIEW false
#endif

#if defined(MODE_RENDER_DEPTH) && !defined(MODE_RENDER_MATERIAL) && !defined(MODE_RENDER_PT_SIGNALS)
#define OUTPUT_IS_DEPTH_PREPASS true
#else
#define OUTPUT_IS_DEPTH_PREPASS false
#endif

/* INPUT ATTRIBS */

#ifdef CLUSTER_DRAW
#include "../vgeo/vgeo_visbuf_inc.glsl"

layout(set = 2, binding = 0, std430) restrict readonly buffer SortedClusters {
	VisbufSortedCluster items[];
}
sorted_clusters;

layout(set = 2, binding = 1, std430) restrict readonly buffer ClusterMeshlets {
	StoredMeshlet items[];
}
cluster_meshlets;

layout(set = 2, binding = 2, std430) restrict readonly buffer ClusterPlacements {
	VisbufPlacement items[];
}
cluster_placements;

layout(set = 2, binding = 3, std430) restrict readonly buffer ClusterVertices {
	StoredVertex items[];
}
cluster_vertices;

layout(set = 2, binding = 4, std430) restrict readonly buffer ClusterTriangles {
	uint packed_bytes[];
}
cluster_triangles;

layout(set = 2, binding = 5, std140) uniform ClusterView {
	VisbufView data;
}
cluster_view;

vec4 color_attrib = vec4(1.0);
vec2 uv_attrib = vec2(0.0);
vec2 uv2_attrib = vec2(0.0);
vec4 custom0_attrib = vec4(0.0);
vec4 custom1_attrib = vec4(0.0);
vec4 custom2_attrib = vec4(0.0);
vec4 custom3_attrib = vec4(0.0);
uvec4 bone_attrib = uvec4(0u);
vec4 weight_attrib = vec4(0.0);

layout(location = 14) out flat uint cluster_mirrored_interp;
#else

// Always contains vertex position in XYZ, can contain tangent angle in W.
layout(location = 0) in vec4 vertex_angle_attrib;

//only for pure render depth when normal is not used

#if defined(NORMAL_USED) || defined(TANGENT_USED)
// Contains Normal/Axis in RG, can contain tangent in BA.
layout(location = 1) in vec4 axis_tangent_attrib;
#endif

// Location 2 is unused.

#if defined(COLOR_USED)
layout(location = 3) in vec4 color_attrib;
#endif

#ifdef UV_USED
layout(location = 4) in vec2 uv_attrib;
#endif

#if defined(UV2_USED) || defined(USE_LIGHTMAP) || defined(MODE_RENDER_MATERIAL)
layout(location = 5) in vec2 uv2_attrib;
#endif

#if defined(CUSTOM0_USED)
layout(location = 6) in vec4 custom0_attrib;
#endif

#if defined(CUSTOM1_USED)
layout(location = 7) in vec4 custom1_attrib;
#endif

#if defined(CUSTOM2_USED)
layout(location = 8) in vec4 custom2_attrib;
#endif

#if defined(CUSTOM3_USED)
layout(location = 9) in vec4 custom3_attrib;
#endif

#if defined(BONES_USED) || defined(USE_PARTICLE_TRAILS)
layout(location = 10) in uvec4 bone_attrib;
#endif

#if defined(WEIGHTS_USED) || defined(USE_PARTICLE_TRAILS)
layout(location = 11) in vec4 weight_attrib;
#endif

#ifdef MOTION_VECTORS
layout(location = 12) in vec4 previous_vertex_attrib;

#if defined(NORMAL_USED) || defined(TANGENT_USED)
layout(location = 13) in vec4 previous_normal_attrib;
#endif

#endif // MOTION_VECTORS

#endif

void axis_angle_to_tbn(vec3 axis, float angle, out vec3 tangent, out vec3 binormal, out vec3 normal) {
	float c = cos(angle);
	float s = sin(angle);
	vec3 omc_axis = (1.0 - c) * axis;
	vec3 s_axis = s * axis;
	tangent = omc_axis.xxx * axis + vec3(c, -s_axis.z, s_axis.y);
	binormal = omc_axis.yyy * axis + vec3(s_axis.z, c, -s_axis.x);
	normal = omc_axis.zzz * axis + vec3(-s_axis.y, s_axis.x, c);
}

/* Varyings */

layout(location = 0) out vec3 vertex_interp;

#ifdef NORMAL_USED
layout(location = 1) out vec3 normal_interp;
#endif

#if defined(COLOR_USED)
layout(location = 2) out vec4 color_interp;
#endif

#ifdef UV_USED
layout(location = 3) out vec2 uv_interp;
#endif

#if defined(UV2_USED) || defined(USE_LIGHTMAP)
layout(location = 4) out vec2 uv2_interp;
#endif

#ifdef TANGENT_USED
layout(location = 5) out vec3 tangent_interp;
layout(location = 6) out vec3 binormal_interp;
#endif

#ifdef MOTION_VECTORS
layout(location = 7) out vec4 screen_position;
layout(location = 8) out vec4 prev_screen_position;
#endif

#ifdef MATERIAL_UNIFORMS_USED
/* clang-format off */
layout(set = MATERIAL_UNIFORM_SET, binding = 0, std140) uniform MaterialUniforms {
#MATERIAL_UNIFORMS
} material;
/* clang-format on */
#endif

float global_time;
bool in_previous_frame = false;

#ifdef MODE_DUAL_PARABOLOID

layout(location = 9) out float dp_clip;

#endif

layout(location = 10) out flat uint instance_index_interp;

#ifdef USE_MULTIVIEW
#extension GL_EXT_multiview : enable
#define ViewIndex gl_ViewIndex

vec3 multiview_uv(vec2 uv) {
	return vec3(uv, ViewIndex);
}
ivec3 multiview_uv(ivec2 uv) {
	return ivec3(uv, int(ViewIndex));
}
layout(location = 11) out vec4 combined_projected;
#else // USE_MULTIVIEW
#define ViewIndex 0
vec2 multiview_uv(vec2 uv) {
	return uv;
}
ivec2 multiview_uv(ivec2 uv) {
	return uv;
}
#endif //USE_MULTIVIEW

#if !defined(MODE_RENDER_DEPTH) && !defined(MODE_UNSHADED) && defined(USE_VERTEX_LIGHTING)
layout(location = 12) out vec4 diffuse_light_interp;
layout(location = 13) out vec4 specular_light_interp;

#include "../scene_forward_vertex_lights_inc.glsl"

void cluster_get_item_range(uint p_offset, out uint item_min, out uint item_max, out uint item_from, out uint item_to) {
	uint item_min_max = cluster_buffer.data[p_offset];
	item_min = item_min_max & 0xFFFFu;
	item_max = item_min_max >> 16;

	item_from = item_min >> 5;
	item_to = (item_max == 0) ? 0 : ((item_max - 1) >> 5) + 1; //side effect of how it is stored, as item_max 0 means no elements
}

uint cluster_get_range_clip_mask(uint i, uint z_min, uint z_max) {
	int local_min = clamp(int(z_min) - int(i) * 32, 0, 31);
	int mask_width = min(int(z_max) - int(z_min), 32 - local_min);
	return bitfieldInsert(uint(0), uint(0xFFFFFFFF), local_min, mask_width);
}
#endif // !defined(MODE_RENDER_DEPTH) && !defined(MODE_UNSHADED) && defined(USE_VERTEX_LIGHTING)

#if defined(POINT_SIZE_USED) && defined(POINT_COORD_USED)
layout(location = 14) out vec2 point_coord_interp;
#endif

invariant gl_Position;

#GLOBALS

#ifdef USE_DOUBLE_PRECISION
// Helper functions for emulating double precision when adding floats.
vec3 quick_two_sum(vec3 a, vec3 b, out vec3 out_p) {
	vec3 s = a + b;
	out_p = b - (s - a);
	return s;
}

vec3 two_sum(vec3 a, vec3 b, out vec3 out_p) {
	vec3 s = a + b;
	vec3 v = s - a;
	out_p = (a - (s - v)) + (b - v);
	return s;
}

vec3 double_add_vec3(vec3 base_a, vec3 prec_a, vec3 base_b, vec3 prec_b, out vec3 out_precision) {
	vec3 s, t, se, te;
	s = two_sum(base_a, base_b, se);
	t = two_sum(prec_a, prec_b, te);
	se += t;
	s = quick_two_sum(s, se, se);
	se += te;
	s = quick_two_sum(s, se, out_precision);
	return s;
}
#endif

uint multimesh_stride() {
	uint stride = sc_multimesh_format_2d() ? 2 : 3;
	stride += sc_multimesh_has_color() ? 1 : 0;
	stride += sc_multimesh_has_custom_data() ? 1 : 0;
	return stride;
}

void vertex_shader(vec3 vertex_input,
#ifdef NORMAL_USED
		in vec3 normal_input,
#endif
#ifdef TANGENT_USED
		in vec3 tangent_input,
		in vec3 binormal_input,
#endif
		in uint instance_index, in uint multimesh_offset, in SceneData scene_data, in mat3x4 in_model_matrix,
#ifdef USE_DOUBLE_PRECISION
		in vec3 model_precision,
#endif
		out vec4 screen_pos) {
	vec4 instance_custom = vec4(0.0);
#if defined(COLOR_USED)
	color_interp = color_attrib;
#endif

	mat4 inv_view_matrix = transpose(mat4(scene_data.inv_view_matrix[0],
			scene_data.inv_view_matrix[1],
			scene_data.inv_view_matrix[2],
			vec4(0.0, 0.0, 0.0, 1.0)));

	mat4 model_matrix = transpose(mat4(in_model_matrix[0],
			in_model_matrix[1],
			in_model_matrix[2],
			vec4(0.0, 0.0, 0.0, 1.0)));

#ifdef USE_DOUBLE_PRECISION
	vec3 view_precision = scene_data.inv_view_precision.xyz;
#endif

	mat3 model_normal_matrix;
	if (bool(instances.data[instance_index].flags & INSTANCE_FLAGS_NON_UNIFORM_SCALE)) {
		model_normal_matrix = transpose(inverse(mat3(model_matrix)));
	} else {
		model_normal_matrix = mat3(model_matrix);
	}

	mat4 matrix;
	mat4 read_model_matrix = model_matrix;

#ifndef CLUSTER_DRAW
	if (sc_multimesh()) {
		//multimesh, instances are for it

#ifdef USE_PARTICLE_TRAILS
		uint trail_size = (instances.data[instance_index].flags >> INSTANCE_FLAGS_PARTICLE_TRAIL_SHIFT) & INSTANCE_FLAGS_PARTICLE_TRAIL_MASK;
		uint stride = 3 + 1 + 1; //particles always uses this format

		uint offset = trail_size * stride * INSTANCE_INDEX;

#ifdef COLOR_USED
		vec4 pcolor;
#endif
		{
			uint boffset = offset + bone_attrib.x * stride;
			matrix = mat4(transforms.data[boffset + 0], transforms.data[boffset + 1], transforms.data[boffset + 2], vec4(0.0, 0.0, 0.0, 1.0)) * weight_attrib.x;
#ifdef COLOR_USED
			pcolor = transforms.data[boffset + 3] * weight_attrib.x;
#endif
		}
		if (weight_attrib.y > 0.001) {
			uint boffset = offset + bone_attrib.y * stride;
			matrix += mat4(transforms.data[boffset + 0], transforms.data[boffset + 1], transforms.data[boffset + 2], vec4(0.0, 0.0, 0.0, 1.0)) * weight_attrib.y;
#ifdef COLOR_USED
			pcolor += transforms.data[boffset + 3] * weight_attrib.y;
#endif
		}
		if (weight_attrib.z > 0.001) {
			uint boffset = offset + bone_attrib.z * stride;
			matrix += mat4(transforms.data[boffset + 0], transforms.data[boffset + 1], transforms.data[boffset + 2], vec4(0.0, 0.0, 0.0, 1.0)) * weight_attrib.z;
#ifdef COLOR_USED
			pcolor += transforms.data[boffset + 3] * weight_attrib.z;
#endif
		}
		if (weight_attrib.w > 0.001) {
			uint boffset = offset + bone_attrib.w * stride;
			matrix += mat4(transforms.data[boffset + 0], transforms.data[boffset + 1], transforms.data[boffset + 2], vec4(0.0, 0.0, 0.0, 1.0)) * weight_attrib.w;
#ifdef COLOR_USED
			pcolor += transforms.data[boffset + 3] * weight_attrib.w;
#endif
		}

		instance_custom = transforms.data[offset + 4];

#ifdef COLOR_USED
		color_interp *= pcolor;
#endif

#else
		uint stride = multimesh_stride();
		uint offset = stride * (INSTANCE_INDEX + multimesh_offset);

		if (sc_multimesh_format_2d()) {
			matrix = mat4(transforms.data[offset + 0], transforms.data[offset + 1], vec4(0.0, 0.0, 1.0, 0.0), vec4(0.0, 0.0, 0.0, 1.0));
			offset += 2;
		} else {
			matrix = mat4(transforms.data[offset + 0], transforms.data[offset + 1], transforms.data[offset + 2], vec4(0.0, 0.0, 0.0, 1.0));
			offset += 3;
		}

		if (sc_multimesh_has_color()) {
#ifdef COLOR_USED
			color_interp *= transforms.data[offset];
#endif
			offset += 1;
		}

		if (sc_multimesh_has_custom_data()) {
			instance_custom = transforms.data[offset];
		}

#endif
		//transpose
		matrix = transpose(matrix);
#if !defined(USE_DOUBLE_PRECISION) || defined(SKIP_TRANSFORM_USED) || defined(VERTEX_WORLD_COORDS_USED) || defined(MODEL_MATRIX_USED)
		// Normally we can bake the multimesh transform into the model matrix, but when using double precision
		// we avoid baking it in so we can emulate high precision.
		read_model_matrix = model_matrix * matrix;
#if !defined(USE_DOUBLE_PRECISION) || defined(SKIP_TRANSFORM_USED) || defined(VERTEX_WORLD_COORDS_USED)
		model_matrix = read_model_matrix;
#endif // !defined(USE_DOUBLE_PRECISION) || defined(SKIP_TRANSFORM_USED) || defined(VERTEX_WORLD_COORDS_USED)
#endif // !defined(USE_DOUBLE_PRECISION) || defined(SKIP_TRANSFORM_USED) || defined(VERTEX_WORLD_COORDS_USED) || defined(MODEL_MATRIX_USED)
		model_normal_matrix = model_normal_matrix * mat3(matrix);
	}
#endif

	vec3 vertex = vertex_input;
#ifdef NORMAL_USED
	vec3 normal_highp = normal_input;
#endif

#ifdef TANGENT_USED
	vec3 tangent = tangent_input;
	vec3 binormal = binormal_input;
#endif

#ifdef UV_USED
	uv_interp = uv_attrib;
#endif

#if defined(UV2_USED) || defined(USE_LIGHTMAP)
	uv2_interp = uv2_attrib;
#endif

#ifdef CLUSTER_DRAW
	vec4 uv_scale = vec4(0.0);
#else
	vec4 uv_scale = instances.data[instance_index].uv_scale;
#endif

	if (uv_scale != vec4(0.0)) { // Compression enabled
#ifdef UV_USED
		uv_interp = (uv_interp - 0.5) * uv_scale.xy;
#endif
#if defined(UV2_USED) || defined(USE_LIGHTMAP)
		uv2_interp = (uv2_interp - 0.5) * uv_scale.zw;
#endif
	}

#ifdef OVERRIDE_POSITION
	vec4 position = vec4(1.0);
#endif

#ifdef USE_MULTIVIEW
	mat4 combined_projection = scene_data.projection_matrix;
	mat4 projection_matrix = scene_data.projection_matrix_view[ViewIndex];
	mat4 inv_projection_matrix = scene_data.inv_projection_matrix_view[ViewIndex];
	vec3 eye_offset = scene_data.eye_offset[ViewIndex].xyz;
#else
	mat4 projection_matrix = scene_data.projection_matrix;
	mat4 inv_projection_matrix = scene_data.inv_projection_matrix;
	vec3 eye_offset = vec3(0.0, 0.0, 0.0);
#endif //USE_MULTIVIEW

//using world coordinates
#if !defined(SKIP_TRANSFORM_USED) && defined(VERTEX_WORLD_COORDS_USED)

	vertex = (model_matrix * vec4(vertex, 1.0)).xyz;

#ifdef NORMAL_USED
	// For correct non-uniform scale handling, normal has to be transformed by normal matrix, but tangent vectors need to use model matrix as is
	normal_highp = model_normal_matrix * normal_highp;
#endif

#ifdef TANGENT_USED
	// For non-uniform scale, this produces non-orthogonal TBNs; ideally binormal should be reconstructed in fragment shader with cross
	tangent = mat3(model_matrix) * tangent;
	binormal = mat3(model_matrix) * binormal;
#endif
#endif

#ifdef Z_CLIP_SCALE_USED
	float z_clip_scale = 1.0;
#endif

	float roughness_highp = 1.0;

	mat4 read_view_matrix = transpose(mat4(scene_data.view_matrix[0],
			scene_data.view_matrix[1],
			scene_data.view_matrix[2],
			vec4(0.0, 0.0, 0.0, 1.0)));

#ifdef USE_DOUBLE_PRECISION
	mat4 modelview = read_view_matrix * model_matrix;

	// We separate the basis from the origin because the basis is fine with single point precision.
	// Then we combine the translations from the model matrix and the view matrix using emulated doubles.
	// We add the result to the vertex and ignore the final lost precision.
	vec3 model_origin = model_matrix[3].xyz;
#ifndef CLUSTER_DRAW
	if (sc_multimesh()) {
		modelview = modelview * matrix;

		vec3 instance_origin = mat3(model_matrix) * matrix[3].xyz;
		model_origin = double_add_vec3(model_origin, model_precision, instance_origin, vec3(0.0), model_precision);
	}
#endif

	// Overwrite the translation part of modelview with improved precision.
	vec3 temp_precision; // Will be ignored.
	modelview[3].xyz = double_add_vec3(model_origin, model_precision, inv_view_matrix[3].xyz, view_precision, temp_precision);
	modelview[3].xyz = mat3(read_view_matrix) * modelview[3].xyz;
#else
	mat4 modelview = read_view_matrix * model_matrix;
#endif
	mat3 modelview_normal = mat3(read_view_matrix) * model_normal_matrix;
	vec2 read_viewport_size = scene_data.viewport_size;

#ifdef POINT_SIZE_USED
	float point_size = 1.0;
#endif

	{
#CODE : VERTEX
	}

	float roughness = roughness_highp;
#ifdef NORMAL_USED
	vec3 normal = normal_highp;
#endif

// using local coordinates (default)
#if !defined(SKIP_TRANSFORM_USED) && !defined(VERTEX_WORLD_COORDS_USED)

	vertex = (modelview * vec4(vertex, 1.0)).xyz;

#ifdef NORMAL_USED
	// For correct non-uniform scale handling, normal has to be transformed by normal matrix, but tangent vectors need to use model matrix as is
	normal = modelview_normal * normal;
#endif

#ifdef TANGENT_USED
	// For non-uniform scale, this produces non-orthogonal TBNs; ideally binormal should be reconstructed in fragment shader with cross
	tangent = mat3(modelview) * tangent;
	binormal = mat3(modelview) * binormal;
#endif
#endif // !defined(SKIP_TRANSFORM_USED) && !defined(VERTEX_WORLD_COORDS_USED)

//using world coordinates
#if !defined(SKIP_TRANSFORM_USED) && defined(VERTEX_WORLD_COORDS_USED)

	vertex = (read_view_matrix * vec4(vertex, 1.0)).xyz;
#ifdef NORMAL_USED
	normal = (read_view_matrix * vec4(normal, 0.0)).xyz;
#endif

#ifdef TANGENT_USED
	binormal = (read_view_matrix * vec4(binormal, 0.0)).xyz;
	tangent = (read_view_matrix * vec4(tangent, 0.0)).xyz;
#endif
#endif

	vertex_interp = vertex;

	// Normalize TBN vectors to account for model/normal transforms that may have scale
#ifdef NORMAL_USED
	normal_interp = normalize(normal);
#endif

#ifdef TANGENT_USED
	tangent_interp = normalize(tangent);
	binormal_interp = normalize(binormal);
#endif

#ifdef MODE_RENDER_DEPTH

#ifdef MODE_DUAL_PARABOLOID

	vertex_interp.z *= scene_data.dual_paraboloid_side;

	dp_clip = vertex_interp.z; //this attempts to avoid noise caused by objects sent to the other parabolloid side due to bias

	//for dual paraboloid shadow mapping, this is the fastest but least correct way, as it curves straight edges

	vec3 vtx = vertex_interp;
	float distance = length(vtx);
	vtx = normalize(vtx);
	vtx.xy /= 1.0 - vtx.z;
	vtx.z = (distance / scene_data.z_far);
	vtx.z = vtx.z * 2.0 - 1.0;
	vertex_interp = vtx;

#endif

#endif //MODE_RENDER_DEPTH

#ifdef OVERRIDE_POSITION
	gl_Position = position;
#else
	gl_Position = projection_matrix * vec4(vertex_interp, 1.0);
#endif

#ifdef USE_MULTIVIEW
	combined_projected = combined_projection * vec4(vertex_interp, 1.0);
#endif

#ifdef MOTION_VECTORS
	screen_pos = gl_Position;
#endif

#if !defined(MODE_RENDER_DEPTH) && !defined(MODE_UNSHADED) && defined(USE_VERTEX_LIGHTING)
	diffuse_light_interp = vec4(0.0);
	specular_light_interp = vec4(0.0);

#ifdef USE_MULTIVIEW
	vec3 view = -normalize(vertex_interp - eye_offset);
	vec2 clip_pos = clamp((combined_projected.xy / combined_projected.w) * 0.5 + 0.5, 0.0, 1.0);
#else
	vec3 view = -normalize(vertex_interp);
	vec2 clip_pos = clamp((gl_Position.xy / gl_Position.w) * 0.5 + 0.5, 0.0, 1.0);
#endif

	uvec2 screen_size = uvec2(1.0 / scene_data.screen_pixel_size);
	uvec2 screen_pixel = clamp(uvec2(clip_pos * vec2(screen_size)), uvec2(0), screen_size - uvec2(1));
	uvec2 cluster_pos = screen_pixel >> implementation_data.cluster_shift;
	uint cluster_offset = (implementation_data.cluster_width * cluster_pos.y + cluster_pos.x) * (implementation_data.max_cluster_element_count_div_32 + 32);
	uint cluster_z = uint(clamp((-vertex_interp.z / scene_data.z_far) * 32.0, 0.0, 31.0));

	if (bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_HAS_OMNI_LIGHTS)) {

		uint cluster_omni_offset = cluster_offset;

		uint item_min;
		uint item_max;
		uint item_from;
		uint item_to;

		cluster_get_item_range(cluster_omni_offset + implementation_data.max_cluster_element_count_div_32 + cluster_z, item_min, item_max, item_from, item_to);

		for (uint i = item_from; i < item_to; i++) {
			uint mask = cluster_buffer.data[cluster_omni_offset + i];
			mask &= cluster_get_range_clip_mask(i, item_min, item_max);
			uint merged_mask = mask;

			while (merged_mask != 0) {
				uint bit = findMSB(merged_mask);
				merged_mask &= ~(1u << bit);
				uint light_index = 32 * i + bit;

				if (!bool(omni_lights.data[light_index].mask & instances.data[instance_index].layer_mask)) {
					continue; //not masked
				}

				if (omni_lights.data[light_index].bake_mode == LIGHT_BAKE_STATIC && bool(instances.data[instance_index].flags & INSTANCE_FLAGS_USE_LIGHTMAP)) {
					continue; // Statically baked light and object uses lightmap, skip
				}

				light_process_omni_vertex(light_index, vertex, view, normal, roughness,
						diffuse_light_interp.rgb, specular_light_interp.rgb);
			}
		}
	}

	if (bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_HAS_SPOT_LIGHTS)) {
		uint cluster_spot_offset = cluster_offset + implementation_data.cluster_type_size;

		uint item_min;
		uint item_max;
		uint item_from;
		uint item_to;

		cluster_get_item_range(cluster_spot_offset + implementation_data.max_cluster_element_count_div_32 + cluster_z, item_min, item_max, item_from, item_to);

		for (uint i = item_from; i < item_to; i++) {
			uint mask = cluster_buffer.data[cluster_spot_offset + i];
			mask &= cluster_get_range_clip_mask(i, item_min, item_max);
			uint merged_mask = mask;

			while (merged_mask != 0) {
				uint bit = findMSB(merged_mask);
				merged_mask &= ~(1u << bit);

				uint light_index = 32 * i + bit;

				if (!bool(spot_lights.data[light_index].mask & instances.data[instance_index].layer_mask)) {
					continue; //not masked
				}

				if (spot_lights.data[light_index].bake_mode == LIGHT_BAKE_STATIC && bool(instances.data[instance_index].flags & INSTANCE_FLAGS_USE_LIGHTMAP)) {
					continue; // Statically baked light and object uses lightmap, skip
				}

				light_process_spot_vertex(light_index, vertex, view, normal, roughness,
						diffuse_light_interp.rgb, specular_light_interp.rgb);
			}
		}
	}

	{ // Directional light.

		// We process the first directional light separately as it may have shadows.
		vec3 directional_diffuse = vec3(0.0);
		vec3 directional_specular = vec3(0.0);

		for (uint i = 0; i < scene_data.directional_light_count; i++) {
			if (!bool(directional_lights.data[i].mask & instances.data[instance_index].layer_mask)) {
				continue; // Not masked, skip.
			}

			if (directional_lights.data[i].bake_mode == LIGHT_BAKE_STATIC && bool(instances.data[instance_index].flags & INSTANCE_FLAGS_USE_LIGHTMAP)) {
				continue; // Statically baked light and object uses lightmap, skip.
			}
			if (i == 0) {
				light_compute_vertex(normal, directional_lights.data[0].direction, view,
						directional_lights.data[0].color * directional_lights.data[0].energy,
						true, roughness,
						directional_diffuse,
						directional_specular);
			} else {
				light_compute_vertex(normal, directional_lights.data[i].direction, view,
						directional_lights.data[i].color * directional_lights.data[i].energy,
						true, roughness,
						diffuse_light_interp.rgb,
						specular_light_interp.rgb);
			}
		}

		// Calculate the contribution from the shadowed light so we can scale the shadows accordingly.
		float diff_avg = dot(diffuse_light_interp.rgb, vec3(0.33333));
		float diff_dir_avg = dot(directional_diffuse, vec3(0.33333));
		if (diff_avg > 0.0) {
			diffuse_light_interp.a = diff_dir_avg / (diff_avg + diff_dir_avg);
		} else {
			diffuse_light_interp.a = 1.0;
		}

		diffuse_light_interp.rgb += directional_diffuse;

		float spec_avg = dot(specular_light_interp.rgb, vec3(0.33333));
		float spec_dir_avg = dot(directional_specular, vec3(0.33333));
		if (spec_avg > 0.0) {
			specular_light_interp.a = spec_dir_avg / (spec_avg + spec_dir_avg);
		} else {
			specular_light_interp.a = 1.0;
		}

		specular_light_interp.rgb += directional_specular;
	}

#endif //!defined(MODE_RENDER_DEPTH) && !defined(MODE_UNSHADED) && defined(USE_VERTEX_LIGHTING)

#ifdef MODE_RENDER_DEPTH
	if (bool(scene_data.flags & SCENE_DATA_FLAGS_USE_PANCAKE_SHADOWS)) {
		if (gl_Position.z >= 0.9999) {
			gl_Position.z = 0.9999;
		}
	}
#endif
#ifdef MODE_RENDER_MATERIAL
	if (bool(scene_data.flags & SCENE_DATA_FLAGS_USE_UV2_MATERIAL)) {
		vec2 uv_dest_attrib;
		if (uv_scale != vec4(0.0)) {
			uv_dest_attrib = (uv2_attrib.xy - 0.5) * uv_scale.zw;
		} else {
			uv_dest_attrib = uv2_attrib.xy;
		}

		vec2 uv_offset = unpackHalf2x16(draw_call.uv_offset);
		gl_Position.xy = (uv_dest_attrib + uv_offset) * 2.0 - 1.0;
		gl_Position.z = 0.00001;
		gl_Position.w = 1.0;
	}
#endif

#ifdef Z_CLIP_SCALE_USED
	if (!bool(scene_data.flags & SCENE_DATA_FLAGS_IN_SHADOW_PASS)) {
		gl_Position.z = mix(gl_Position.w, gl_Position.z, z_clip_scale);
	}
#endif

#ifdef POINT_SIZE_USED
	if (sc_emulate_point_size) {
		vec2 point_coords[6] = vec2[](
				vec2(0, 1),
				vec2(0, 0),
				vec2(1, 1),
				vec2(0, 0),
				vec2(1, 0),
				vec2(1, 1));

		vec2 point_coord = point_coords[gl_VertexIndex % 6];
		gl_Position.xy += (point_coord * 2.0 - 1.0) * (point_size / scene_data.viewport_size) * gl_Position.w;

#ifdef POINT_COORD_USED
		point_coord_interp = point_coord;
#endif
	} else {
		gl_PointSize = point_size;
	}
#endif
}

void _unpack_vertex_attributes(vec4 p_vertex_in, vec3 p_compressed_aabb_position, vec3 p_compressed_aabb_size,
#if defined(NORMAL_USED) || defined(TANGENT_USED)
		vec4 p_normal_in,
#ifdef NORMAL_USED
		out vec3 r_normal,
#endif
		out vec3 r_tangent,
		out vec3 r_binormal,
#endif
		out vec3 r_vertex) {

	r_vertex = p_vertex_in.xyz * p_compressed_aabb_size + p_compressed_aabb_position;
#ifdef NORMAL_USED
	r_normal = oct_to_vec3(p_normal_in.xy * 2.0 - 1.0);
#endif

#if defined(NORMAL_USED) || defined(TANGENT_USED)

	float binormal_sign;

	// This works because the oct value (0, 1) maps onto (0, 0, -1) which encodes to (1, 1).
	// Accordingly, if p_normal_in.z contains octahedral values, it won't equal (0, 1).
	if (p_normal_in.z > 0.0 || p_normal_in.w < 1.0) {
		// Uncompressed format.
		vec2 signed_tangent_attrib = p_normal_in.zw * 2.0 - 1.0;
		r_tangent = oct_to_vec3(vec2(signed_tangent_attrib.x, abs(signed_tangent_attrib.y) * 2.0 - 1.0));
		binormal_sign = sign(signed_tangent_attrib.y);
		r_binormal = normalize(cross(r_normal, r_tangent) * binormal_sign);
	} else {
		// Compressed format.
		float angle = p_vertex_in.w;
		binormal_sign = angle > 0.5 ? 1.0 : -1.0; // 0.5 does not exist in UNORM16, so values are either greater or smaller.
		angle = abs(angle * 2.0 - 1.0) * M_PI; // 0.5 is basically zero, allowing to encode both signs reliably.
		vec3 axis = r_normal;
		axis_angle_to_tbn(axis, angle, r_tangent, r_binormal, r_normal);
		r_binormal *= binormal_sign;
	}
#endif
}

#ifdef CLUSTER_DRAW
void main() {
	VisbufSortedCluster cluster = sorted_clusters.items[gl_InstanceIndex];
	MeshletDesc meshlet = vgeo_load_meshlet(cluster_meshlets.items[cluster.meshlet_index]);
	uint triangle_index = uint(gl_VertexIndex) / 3u;
	uint corner = uint(gl_VertexIndex) % 3u;
	if (triangle_index >= meshlet.triangle_count) {
		gl_Position = vec4(-2.0, -2.0, 0.0, 1.0);
		return;
	}
	VisbufPlacement placement = cluster_placements.items[cluster.placement_index];
	bool mirrored = vgeo_is_mirrored(placement);
	if (mirrored && corner > 0u) {
		corner = 3u - corner;
	}
	uint local_vertex = vgeo_load_corner(cluster_triangles.packed_bytes, meshlet, triangle_index, corner);
	uint vertex_place = vgeo_find_vertex(cluster_triangles.packed_bytes, meshlet, local_vertex);
	ResidentVertex resident = vgeo_unpack_vertex(vgeo_load_vertex(cluster_vertices.items, vertex_place, meshlet), meshlet);

	uint instance_index = cluster.instance_row;
	instance_index_interp = instance_index;
	cluster_mirrored_interp = mirrored ? 1u : 0u;

	color_attrib = unpackUnorm4x8(resident.color_rgba8);
	uv_attrib = resident.uv;
	vec3 vertex = resident.position;
#if defined(NORMAL_USED) || defined(TANGENT_USED)
	vec3 normal = resident.normal;
#endif
#ifdef TANGENT_USED
	vec3 tangent = resident.tangent;
	vec3 binormal = normalize(cross(normal, tangent) * resident.tangent_sign);
#endif

	vec4 screen_position;
	global_time = scene_data_block.data.time;
	in_previous_frame = false;
	vertex_shader(vertex,
#ifdef NORMAL_USED
			normal,
#endif
#ifdef TANGENT_USED
			tangent,
			binormal,
#endif
			instance_index, 0u, scene_data_block.data, mat3x4(placement.rows[0], placement.rows[1], placement.rows[2]),
#ifdef USE_DOUBLE_PRECISION
			placement.low_origin_scale.xyz,
#endif
			screen_position);
	precise vec4 clip = vgeo_project_vertex(placement, cluster_view.data, vertex, vgeo_get_pull(cluster.draw_flags >> 24u));
	precise float clip_z = clip.z * vgeo_get_depth_rank(cluster_view.data, cluster.placement_index, 0u);
	gl_Position = vec4(clip.xy, clip_z, clip.w);
}
#else
void main() {
	uint instance_index = draw_call.instance_index;
	if (!sc_multimesh()) {
		instance_index += INSTANCE_INDEX;
	}

	instance_index_interp = instance_index;

#ifdef MOTION_VECTORS
	// Previous vertex.
	vec3 prev_vertex;
#ifdef NORMAL_USED
	vec3 prev_normal;
#endif
#if defined(NORMAL_USED) || defined(TANGENT_USED)
	vec3 prev_tangent;
	vec3 prev_binormal;
#endif

	_unpack_vertex_attributes(
			previous_vertex_attrib,
			instances.data[instance_index].compressed_aabb_position_pad.xyz,
			instances.data[instance_index].compressed_aabb_size_pad.xyz,

#if defined(NORMAL_USED) || defined(TANGENT_USED)
			previous_normal_attrib,
#ifdef NORMAL_USED
			prev_normal,
#endif
			prev_tangent,
			prev_binormal,
#endif
			prev_vertex);

	global_time = scene_data_block.prev_data.time;
	in_previous_frame = true;
	vertex_shader(prev_vertex,
#ifdef NORMAL_USED
			prev_normal,
#endif
#ifdef TANGENT_USED
			prev_tangent,
			prev_binormal,
#endif
			instance_index, draw_call.multimesh_motion_vectors_previous_offset, scene_data_block.prev_data, instances.data[instance_index].prev_transform,
#ifdef USE_DOUBLE_PRECISION
			instances.data[instance_index].prev_model_precision.xyz,
#endif
			prev_screen_position);
#else
	// Unused output.
	vec4 screen_position;
#endif

	vec3 vertex;
#ifdef NORMAL_USED
	vec3 normal;
#endif
#if defined(NORMAL_USED) || defined(TANGENT_USED)
	vec3 tangent;
	vec3 binormal;
#endif

	_unpack_vertex_attributes(
			vertex_angle_attrib,
			instances.data[instance_index].compressed_aabb_position_pad.xyz,
			instances.data[instance_index].compressed_aabb_size_pad.xyz,
#if defined(NORMAL_USED) || defined(TANGENT_USED)
			axis_tangent_attrib,
#ifdef NORMAL_USED
			normal,
#endif
			tangent,
			binormal,
#endif
			vertex);

	// Current vertex.
	global_time = scene_data_block.data.time;
	in_previous_frame = false;
	vertex_shader(vertex,
#ifdef NORMAL_USED
			normal,
#endif
#ifdef TANGENT_USED
			tangent,
			binormal,
#endif
			instance_index, draw_call.multimesh_motion_vectors_current_offset, scene_data_block.data, instances.data[instance_index].transform,
#ifdef USE_DOUBLE_PRECISION
			instances.data[instance_index].model_precision.xyz,
#endif

			screen_position);
}
#endif

#[fragment]

#version 450

#VERSION_DEFINES

#define SHADER_IS_SRGB false
#define SHADER_SPACE_FAR 0.0

#ifdef USE_MULTIVIEW
#define OUTPUT_IS_MULTIVIEW true
#else
#define OUTPUT_IS_MULTIVIEW false
#endif

#if defined(MODE_RENDER_DEPTH) && !defined(MODE_RENDER_MATERIAL) && !defined(MODE_RENDER_PT_SIGNALS)
#define OUTPUT_IS_DEPTH_PREPASS true
#else
#define OUTPUT_IS_DEPTH_PREPASS false
#endif

/* Include half precision types. */
#include "../half_inc.glsl"
#include "scene_forward_clustered_inc.glsl"

/* Varyings */

#ifdef CLUSTER_DRAW
#define discard
#define SURFACE_FACES_CAMERA (gl_FrontFacing != (cluster_mirrored_interp != 0u))
layout(early_fragment_tests) in;
layout(location = 14) in flat uint cluster_mirrored_interp;
#else
#define SURFACE_FACES_CAMERA gl_FrontFacing
#endif

#if !defined(CLUSTER_DRAW) && defined(TEXTURE_STREAMING) && !defined(MODE_RENDER_DEPTH) && (defined(UV_USED) || defined(STREAMING_LOD_USED))
// Since material feedback writes to a ssbo buffer, early fragment tests likely get disabled by the
// driver so unless we want really bad performance, we need to force enable it again.
//
// To Early-Z, or Not To Early-Z
//  - https://therealmjp.github.io/posts/to-earlyz-or-not-to-earlyz/#uavsstorage-texturesstorage-buffers
#if defined(ALPHA_SCISSOR_USED) || defined(ALPHA_HASH_USED) || defined(ENABLE_CLIP_ALPHA) || defined(UBERSHADER) || defined(DISCARD_USED) || defined(DITHERED_INSTANCE_FADE)
#define TEXTURE_STREAMING_MAY_DISCARD
#endif

#if defined(DEPTH_TEST_DISABLED_USED) || defined(DEPTH_DRAW_NEVER_USED) || (defined(TEXTURE_STREAMING_DEPTH_PREPASS) && !defined(DEPTH_DRAW_ALWAYS_USED))
#define TEXTURE_STREAMING_NO_DEPTH_WRITE
#endif

#if !defined(DEPTH_USED) && (!defined(TEXTURE_STREAMING_MAY_DISCARD) || (defined(TEXTURE_STREAMING_NO_DEPTH_WRITE) && !defined(STENCIL_WRITE_USED)))
layout(early_fragment_tests) in;
#endif
#endif // TEXTURE_STREAMING

layout(location = 0) in vec3 vertex_interp;

#ifdef NORMAL_USED
layout(location = 1) in vec3 normal_interp;
#endif

#if defined(COLOR_USED)
layout(location = 2) in vec4 color_interp;
#endif

#ifdef UV_USED
layout(location = 3) in vec2 uv_interp;
#endif

#include "../scene_forward_streaming_inc.glsl"

#ifdef STREAMING_LOD_USED
float streaming_lod = 32.0; // Defaults to value past the coursest quality.
#endif

#if defined(UV2_USED) || defined(USE_LIGHTMAP)
layout(location = 4) in vec2 uv2_interp;
#endif

#ifdef TANGENT_USED
layout(location = 5) in vec3 tangent_interp;
layout(location = 6) in vec3 binormal_interp;
#endif

#ifdef MOTION_VECTORS
layout(location = 7) in vec4 screen_position;
layout(location = 8) in vec4 prev_screen_position;
#endif

#ifdef MODE_DUAL_PARABOLOID

layout(location = 9) in float dp_clip;

#endif

layout(location = 10) in flat uint instance_index_interp;

#ifdef USE_LIGHTMAP
#include "../bicubic_filter_inc.glsl"
#endif //USE_LIGHTMAP

#ifdef USE_MULTIVIEW
#extension GL_EXT_multiview : enable
#define ViewIndex gl_ViewIndex
vec3 multiview_uv(vec2 uv) {
	return vec3(uv, ViewIndex);
}
ivec3 multiview_uv(ivec2 uv) {
	return ivec3(uv, int(ViewIndex));
}
layout(location = 11) in vec4 combined_projected;
#else // USE_MULTIVIEW
#define ViewIndex 0
vec2 multiview_uv(vec2 uv) {
	return uv;
}
ivec2 multiview_uv(ivec2 uv) {
	return uv;
}
#endif // !USE_MULTIVIEW
#if !defined(MODE_RENDER_DEPTH) && !defined(MODE_UNSHADED) && defined(USE_VERTEX_LIGHTING)
layout(location = 12) in vec4 diffuse_light_interp;
layout(location = 13) in vec4 specular_light_interp;
#endif

#if defined(POINT_SIZE_USED) && defined(POINT_COORD_USED)
layout(location = 14) in vec2 point_coord_interp;
#endif

#if defined(MOTION_VECTORS) && defined(DEPTH_USED)
mat4 motion_prev_projection_matrix() {
#ifdef USE_MULTIVIEW
	return scene_data_block.prev_data.projection_matrix_view[ViewIndex];
#else
	return scene_data_block.prev_data.projection_matrix;
#endif
}
#endif

//defines to keep compatibility with vertex

#ifdef USE_MULTIVIEW
#define projection_matrix scene_data.projection_matrix_view[ViewIndex]
#define inv_projection_matrix scene_data.inv_projection_matrix_view[ViewIndex]
#else
#define projection_matrix scene_data.projection_matrix
#define inv_projection_matrix scene_data.inv_projection_matrix
#endif

#define global_time scene_data_block.data.time
#define in_previous_frame false

#if defined(ENABLE_SSS) && defined(ENABLE_TRANSMITTANCE)
//both required for transmittance to be enabled
#define LIGHT_TRANSMITTANCE_USED
#endif

#ifdef MATERIAL_UNIFORMS_USED
/* clang-format off */
layout(set = MATERIAL_UNIFORM_SET, binding = 0, std140) uniform MaterialUniforms {
#MATERIAL_UNIFORMS
} material;
/* clang-format on */
#endif

#GLOBALS

#ifdef MODE_RENDER_DEPTH

#ifdef MODE_RENDER_MATERIAL

layout(location = 0) out vec4 albedo_output_buffer;
layout(location = 1) out vec4 normal_output_buffer;
layout(location = 2) out vec4 orm_output_buffer;
layout(location = 3) out vec4 emission_output_buffer;
layout(location = 4) out float depth_output_buffer;

#endif // MODE_RENDER_MATERIAL

#ifdef MODE_RENDER_NORMAL_ROUGHNESS
layout(location = 0) out vec4 normal_roughness_output_buffer;

#ifdef MODE_RENDER_VOXEL_GI
layout(location = 1) out uvec2 voxel_gi_buffer;
#endif
#ifdef MODE_RENDER_PT_SIGNALS
layout(location = 1) out vec4 pt_albedo_metallic_output_buffer;
layout(location = 2) out vec4 pt_specular_f0_output_buffer;
#endif

#endif //MODE_RENDER_NORMAL
#else // RENDER DEPTH

#ifdef MODE_SEPARATE_SPECULAR

layout(location = 0) out vec4 diffuse_buffer; //diffuse (rgb) and roughness
layout(location = 1) out vec4 specular_buffer; //specular and SSS (subsurface scatter)
#ifdef SSS_RADIUS_OUTPUT
layout(location = 6) out vec4 sss_radius_buffer;
#endif
#else

layout(location = 0) out vec4 frag_color;
#endif // MODE_SEPARATE_SPECULAR

#endif // RENDER DEPTH

#ifdef MOTION_VECTORS
#ifdef TEMPORAL_METADATA
layout(location = 2) out vec4 motion_vector;
#else
layout(location = 2) out vec2 motion_vector;
#endif
#endif

#ifdef MODE_BOUNCE_SOURCE
layout(location = 3) out vec4 bounce_source;
#endif
#ifdef MODE_REFLECTION_SOURCE
layout(location = 4) out vec4 reflection_source;
#endif

#ifdef MOTION_VECTORS
layout(location = 5) out float reactive_output;
#endif

#include "../scene_forward_aa_inc.glsl"

#if !defined(MODE_RENDER_DEPTH) && (defined(INDIRECT_DIFFUSE_WEIGHT_USED) || defined(INDIRECT_SPECULAR_WEIGHT_USED) || defined(INDIRECT_COAT_USED) || defined(DECAL_COVERAGE_USED))
#define DECAL_COVERAGE_TRACKED
float decal_coverage;
#endif

#if defined(DIRECT_DIFFUSE_WEIGHT_USED) && !(defined(USE_VERTEX_LIGHTING) && defined(LIGHT_CODE_USED))
#define DIRECT_DIFFUSE_WEIGHTED
#endif

#ifndef MODE_RENDER_DEPTH
vec3 debug_lighting_source(vec4 p_weights, float p_surfel_share) {
#ifdef USE_LIGHTMAP
	const vec3 gi_color = vec3(0.0, 1.0, 1.0);
#else
	const vec3 gi_color = vec3(1.0, 0.5, 0.0);
#endif
	return min(p_weights.x * vec3(0.1, 0.3, 1.0) + p_weights.y * mix(gi_color, vec3(0.0, 0.8, 0.8), p_surfel_share) + p_weights.z * vec3(0.0, 1.0, 0.0) + p_weights.w * vec3(1.0, 0.0, 1.0), vec3(1.0));
}

vec3 debug_lighting_component(uint p_component, vec3 p_direct_diffuse, vec3 p_direct_specular, vec3 p_indirect_diffuse, vec3 p_indirect_specular, vec3 p_emission, vec4 p_fog, float p_ssr_confidence, float p_persistent_ao, vec4 p_specular_source, vec4 p_ambient_source, float p_surfel_share, vec4 p_reflection_debug) {
	switch (p_component) {
		case 1u:
			return p_direct_diffuse;
		case 2u:
			return p_direct_specular;
		case 3u:
			return p_indirect_diffuse;
		case 4u:
			return p_indirect_specular;
		case 5u:
			return p_emission;
		case 6u:
			return vec3(p_fog.a);
		case 7u:
			return p_fog.rgb;
		case 8u:
			return vec3(p_ssr_confidence);
		case 11u:
			return vec3(p_persistent_ao);
		case 12u:
			return debug_lighting_source(p_specular_source, 0.0);
		case 14u:
			return p_reflection_debug.xyz;
		case 15u:
			return vec3(p_reflection_debug.w);
		case 16u:
			return p_indirect_specular;
	}
	return debug_lighting_source(p_ambient_source, p_surfel_share);
}
#endif

#if !defined(MODE_RENDER_DEPTH) && !defined(MODE_UNSHADED)

// Default to SPECULAR_SCHLICK_GGX.
#if !defined(SPECULAR_DISABLED) && !defined(SPECULAR_SCHLICK_GGX) && !defined(SPECULAR_TOON)
#define SPECULAR_SCHLICK_GGX
#endif

#include "../scene_forward_gi_inc.glsl"
#include "../scene_forward_lights_inc.glsl"

#endif //!defined(MODE_RENDER_DEPTH) && !defined(MODE_UNSHADED)

#ifndef MODE_RENDER_DEPTH

vec4 volumetric_fog_process(vec2 screen_uv, float z) {
	vec3 fog_pos = vec3(screen_uv, z * implementation_data.volumetric_fog_inv_length);
	if (fog_pos.z < 0.0) {
		return vec4(0.0, 0.0, 0.0, 1.0);
	} else if (fog_pos.z < 1.0) {
		fog_pos.z = pow(fog_pos.z, implementation_data.volumetric_fog_detail_spread);
		float inv_depth = 1.0 / float(max(textureSize(sampler3D(volumetric_fog_texture, SAMPLER_LINEAR_CLAMP), 0).z, 1));
		float pullback_taper = 1.0 - smoothstep(0.25, 0.65, fog_pos.z);
		fog_pos.z = max(fog_pos.z - inv_depth * pullback_taper, 0.0);
	}

	return texture(sampler3D(volumetric_fog_texture, SAMPLER_LINEAR_CLAMP), fog_pos);
}

#include "../far_shadow_inc.glsl"

float directional_cloud_shadow(uint p_index, vec3 p_vertex) {
	vec2 uv = vec2(dot(directional_lights.data[p_index].cloud_shadow_u.xyz, p_vertex), dot(directional_lights.data[p_index].cloud_shadow_v.xyz, p_vertex)) + vec2(directional_lights.data[p_index].cloud_shadow_u.w, directional_lights.data[p_index].cloud_shadow_v.w);
	float transmittance = pow(texture(sampler2D(cloud_shadow_textures[p_index], SAMPLER_LINEAR_WITH_MIPMAPS_REPEAT), uv).r, directional_lights.data[p_index].cloud_shadow_exponent);
	float below = clamp(-dot(directional_lights.data[p_index].cloud_shadow_plane, vec4(p_vertex, 1.0)), 0.0, 1.0);
	return mix(1.0, transmittance, directional_lights.data[p_index].cloud_shadow_strength * below);
}

vec4 fog_process(vec3 vertex) {
	vec3 fog_color = scene_data_block.data.fog_light_color;

	if (scene_data_block.data.fog_aerial_perspective > 0.0 && !implementation_data.aerial_perspective_enabled) {
		vec3 sky_fog_color = vec3(0.0);
		vec3 cube_view = scene_data_block.data.radiance_inverse_xform * vertex;
		// mip_level always reads from the second mipmap and higher so the fog is always slightly blurred
		float mip_level = mix(1.0 / MAX_ROUGHNESS_LOD, 1.0, 1.0 - (abs(vertex.z) - scene_data_block.data.z_near) / (scene_data_block.data.z_far - scene_data_block.data.z_near));
#ifdef USE_RADIANCE_OCTMAP_ARRAY
		float roughness_lod, blend;
		blend = modf(mip_level * MAX_ROUGHNESS_LOD, roughness_lod);
		float cube_lod = vec3_to_oct_lod(dFdx(cube_view), dFdy(cube_view), scene_data_block.data.radiance_pixel_size);
		vec2 cube_uv = vec3_to_oct_with_border(cube_view, vec2(scene_data_block.data.radiance_border_size, 1.0 - scene_data_block.data.radiance_border_size * 2.0));
		vec3 sky_sample_a = textureLod(sampler2DArray(radiance_octmap, DEFAULT_SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP), vec3(cube_uv, roughness_lod), cube_lod).rgb;
		vec3 sky_sample_b = textureLod(sampler2DArray(radiance_octmap, DEFAULT_SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP), vec3(cube_uv, roughness_lod + 1), cube_lod).rgb;
		sky_fog_color = mix(sky_sample_a, sky_sample_b, blend);
#else
		float roughness_lod = mip_level * MAX_ROUGHNESS_LOD;
		vec2 cube_uv = vec3_to_oct_with_border(cube_view, vec2(scene_data_block.data.radiance_border_size, 1.0 - scene_data_block.data.radiance_border_size * 2.0));
		sky_fog_color = textureLod(sampler2D(radiance_octmap, DEFAULT_SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP), cube_uv, roughness_lod).rgb;
#endif //USE_RADIANCE_OCTMAP_ARRAY
		fog_color = mix(fog_color, sky_fog_color, scene_data_block.data.fog_aerial_perspective);
	}

	float vertex_dist = length(vertex);
	if (scene_data_block.data.fog_sun_scatter > 0.001) {
		vec3 view = vertex / max(vertex_dist, 1e-6);

		for (uint i = 0; i < scene_data_block.data.directional_light_count; i++) {
			vec3 light_color = directional_lights.data[i].color * directional_lights.data[i].energy;
			if (directional_lights.data[i].cloud_shadow_strength > 0.0) {
				light_color *= directional_cloud_shadow(i, vec3(0.0));
			}
			float s = max(dot(view, directional_lights.data[i].direction), 0.0);
			s *= s;
			s *= s;
			fog_color += light_color * (s * s) * scene_data_block.data.fog_sun_scatter;
		}
	}

	float fog_amount = 0.0;

	if (sc_use_depth_fog()) {
		float fog_z = smoothstep(scene_data_block.data.fog_depth_begin, scene_data_block.data.fog_depth_end, vertex_dist);
		fog_amount = pow(fog_z, scene_data_block.data.fog_depth_curve) * scene_data_block.data.fog_density;
	} else {
		fog_amount = 1.0 - exp(min(0.0, -vertex_dist * scene_data_block.data.fog_density));
	}

	if (abs(scene_data_block.data.fog_height_density) >= 0.0001) {
		float camera_y = scene_data_block.data.inv_view_matrix[1].w;
#ifdef USE_DOUBLE_PRECISION
		camera_y = -camera_y;
#endif
		float y = dot(scene_data_block.data.inv_view_matrix[1].xyz, vertex) + camera_y;
		float y_dist = y - scene_data_block.data.fog_height;
		float vfog_amount = 1.0 - exp(min(0.0, y_dist * scene_data_block.data.fog_height_density));
		fog_amount = max(vfog_amount, fog_amount);
	}

	return vec4(fog_color, fog_amount);
}

void cluster_get_item_range(uint p_offset, out uint item_min, out uint item_max, out uint item_from, out uint item_to) {
	uint item_min_max = cluster_buffer.data[p_offset];
	item_min = item_min_max & 0xFFFFu;
	item_max = item_min_max >> 16;

	item_from = item_min >> 5;
	item_to = (item_max == 0) ? 0 : ((item_max - 1) >> 5) + 1; //side effect of how it is stored, as item_max 0 means no elements
}

uint cluster_get_range_clip_mask(uint i, uint z_min, uint z_max) {
	int local_min = clamp(int(z_min) - int(i) * 32, 0, 31);
	int mask_width = min(int(z_max) - int(z_min), 32 - local_min);
	return bitfieldInsert(uint(0), uint(0xFFFFFFFF), local_min, mask_width);
}

#if !defined(USE_SHADOW_TO_OPACITY) && !defined(USE_VERTEX_LIGHTING) && !defined(USE_MULTIVIEW) && !defined(MODE_RENDER_DEPTH) && !defined(MODE_UNSHADED)
#define DIRECT_RESAMPLED_ROUTE
#if !defined(LIGHT_CODE_USED) && !defined(LIGHT_RIM_USED) && !defined(LIGHT_TRANSMITTANCE_USED)
#define DIRECT_TAIL_FOLD
#endif
#include "../../../../../GardenCore/rendering/gi_stack/shaders/di_sampler_inc.glsl"

uint direct_record_meta = 0u;
vec3 direct_record_vertex = vec3(0.0);
vec3 direct_record_normal = vec3(0.0);
uvec4 direct_tail_pack = uvec4(0u);
#define direct_record_heads (int(direct_record_meta & 7u))
#define direct_record_tails (int((direct_record_meta >> 3) & 7u))
#define direct_record_ok ((direct_record_meta & 0x40u) != 0u)
#define direct_record_check ((direct_record_meta & 0x80u) != 0u)
#define direct_no_layer ((direct_record_meta & 0x100u) != 0u)
#define direct_route_loaded ((direct_record_meta & 0x200u) != 0u)

void direct_record_begin(in SceneData scene_data, vec3 p_vertex) {
	direct_record_meta = 0u;
	if (!sc_use_direct_resampled()) {
		return;
	}
	ivec2 pixel = ivec2(gl_FragCoord.xy);
	int layers = textureSize(usampler2DArray(direct_resampled, SAMPLER_NEAREST_CLAMP), 0).z;
	if (layers < 2) {
		return;
	}
	uvec2 head = texelFetch(usampler2DArray(direct_resampled, SAMPLER_NEAREST_CLAMP), ivec3(pixel, 0), 0).xy;
	float depth = uintBitsToFloat(head.y & 0x7FFFFFFFu);
	if (!(depth > 0.0)) {
		return;
	}
	vec2 uv = (vec2(pixel) + 0.5) * scene_data.screen_pixel_size;
	vec4 view_h = inv_projection_matrix * vec4(uv * 2.0 - 1.0, depth, 1.0);
	direct_record_vertex = view_h.xyz / view_h.w;
	float record_depth = max(-direct_record_vertex.z, 1e-4);
	if (abs(-p_vertex.z - record_depth) > 0.01 * record_depth) {
		return;
	}
	direct_record_normal = di_oct_decode(unpackSnorm2x16(head.x));
	int tails = layers - 1;
	int heads = textureSize(sampler2DArray(direct_shadow_slots, SAMPLER_NEAREST_CLAMP), 0).z - 1 - tails;
	if (heads >= 0 && heads <= 7 && tails <= 7) {
		direct_record_meta = uint(heads) | (uint(tails) << 3) | 0x40u | ((head.y & 0x80000000u) != 0u ? 0x80u : 0u);
	}
}

int direct_route(uint p_flags, vec3 p_position, float p_inv_radius) {
	direct_head_layer = -1;
	direct_tail_layer = -1;
	if (!direct_record_ok || (p_flags & 1u) == 0u) {
		return -1;
	}
	vec3 rel = p_position - direct_record_vertex;
	if (dot(rel, rel) * p_inv_radius * p_inv_radius >= 1.0 || dot(direct_record_normal, rel) <= 0.0) {
		return -1;
	}
	ivec2 pixel = ivec2(gl_FragCoord.xy);
	if (!direct_route_loaded) {
		direct_own_load(pixel);
		uvec4 packed_tails = uvec4(0u);
		for (int k = 0; k < 7; k++) {
			if (k < direct_record_tails) {
				uint tail_slot = texelFetch(usampler2DArray(direct_resampled, SAMPLER_NEAREST_CLAMP), ivec3(pixel, k + 1), 0).x;
				packed_tails[k & 3] |= (tail_slot <= 0xFFFFu ? tail_slot : 0u) << uint((k >> 2) * 16);
			}
		}
		direct_tail_pack = packed_tails;
		direct_record_meta |= 0x200u;
	}
	uint slot_pair = direct_slot_pair((p_flags >> 1) & 0xFFFFu);
	uint head_match = direct_match_flags(direct_own_pack, slot_pair) & ((1u << uint(direct_record_heads)) - 1u);
	if (head_match != 0u) {
		direct_head_layer = findLSB(head_match);
		return -1;
	}
	int passes = bitCount(direct_match_flags(direct_tail_pack, slot_pair) & ((1u << uint(direct_record_tails)) - 1u));
	if (passes == 0 && direct_record_check) {
		direct_record_meta |= 0x100u;
	}
	return passes;
}

#ifdef DIRECT_TAIL_FOLD
void direct_tail_fold(uint p_flags, vec3 p_live_color) {
	uint slot = (p_flags >> 1) & 0xFFFFu;
	uint tail_match = direct_match_flags(direct_tail_pack, direct_slot_pair(slot)) & ((1u << uint(direct_record_tails)) - 1u);
	ivec2 pixel = ivec2(gl_FragCoord.xy);
#ifndef SHADOWS_DISABLED
	bool use_factor = sc_use_direct_shadow();
	half strength = half(float((p_flags >> 17) & 0xFFu) / 255.0);
#endif
	vec3 total = vec3(0.0);
	vec3 mean_color = vec3(0.0);
	bool mean_loaded = false;
	while (tail_match != 0u) {
		int k = findLSB(tail_match);
		tail_match &= tail_match - 1u;
		float weight = uintBitsToFloat(texelFetch(usampler2DArray(direct_resampled, SAMPLER_NEAREST_CLAMP), ivec3(pixel, k + 1), 0).y);
		float scale = abs(weight) / float(max(direct_record_tails - (sc_use_direct_emitters() ? 1 : 0), 1));
#ifndef SHADOWS_DISABLED
		if (use_factor) {
			scale *= float(mix(half(1.0), half(texelFetch(sampler2DArray(direct_shadow_factors, SAMPLER_NEAREST_CLAMP), ivec3(pixel, direct_record_heads + k), 0).r), strength));
		}
#endif
		vec3 tail_color = p_live_color;
		if (!(weight < 0.0)) {
			if (!mean_loaded) {
				DirectSlotData data = direct_slots.data[slot];
				mean_color = vec3(data.mean_r, data.mean_g, data.mean_b);
				mean_loaded = true;
			}
			tail_color = mean_color;
		}
		total += scale * tail_color;
	}
	direct_tail_layer = -2;
	direct_tail_color = total;
}
#else
float direct_tail_pass(uint p_flags, vec3 p_live_color, int p_pass) {
	uint slot = (p_flags >> 1) & 0xFFFFu;
	uint tail_match = direct_match_flags(direct_tail_pack, direct_slot_pair(slot)) & ((1u << uint(direct_record_tails)) - 1u);
	for (int p = 0; p < p_pass; p++) {
		tail_match &= tail_match - 1u;
	}
	if (tail_match == 0u) {
		return 0.0;
	}
	int k = findLSB(tail_match);
	ivec2 pixel = ivec2(gl_FragCoord.xy);
	uvec2 entry = texelFetch(usampler2DArray(direct_resampled, SAMPLER_NEAREST_CLAMP), ivec3(pixel, k + 1), 0).xy;
	direct_tail_layer = direct_record_heads + k;
	float weight = uintBitsToFloat(entry.y);
	DirectSlotData data = direct_slots.data[slot];
	direct_tail_color = weight < 0.0 ? p_live_color : vec3(data.mean_r, data.mean_g, data.mean_b);
	return abs(weight) / float(max(direct_record_tails - (sc_use_direct_emitters() ? 1 : 0), 1));
}
#endif
#endif

float specular_occlusion_cone(float p_ao, float p_roughness, vec3 p_bent_normal, vec3 p_reflection) {
	float cos_a_v = sqrt(1.0 - clamp(p_ao, 0.0, 1.0));
	float limited_roughness = max(p_roughness, 0.01);
	float cos_a_s = exp2((-log(10.0) / log(2.0)) * limited_roughness * limited_roughness);
	float cos_b = dot(p_bent_normal, p_reflection);

	float r1 = acos(clamp(cos_a_v, -1.0, 1.0));
	float r2 = acos(clamp(cos_a_s, -1.0, 1.0));
	float d = acos(clamp(cos_b, -1.0, 1.0));
	float area = 0.0;

	if (d <= max(r1, r2) - min(r1, r2)) {
		area = M_TAU - M_TAU * max(cos_a_v, cos_a_s);
	} else if (d >= r1 + r2) {
		area = 0.0;
	} else {
		float delta = abs(r1 - r2);
		float x = 1.0 - clamp((d - delta) / (r1 + r2 - delta), 0.0, 1.0);
		area = smoothstep(0.0, 1.0, x);
		area *= M_TAU - M_TAU * max(cos_a_v, cos_a_s);
	}

	return area / (M_TAU * (1.0 - cos_a_s));
}

float specular_occlusion_lagarde(float p_n_dot_v, float p_ao, float p_alpha) {
	if (p_ao >= 1.0) {
		return 1.0;
	}
	return clamp(pow(p_n_dot_v + p_ao, exp2(-16.0 * p_alpha - 1.0)) - 1.0 + p_ao, 0.0, 1.0);
}

#endif //!MODE_RENDER DEPTH

#if defined(MODE_RENDER_NORMAL_ROUGHNESS) || defined(MODE_RENDER_MATERIAL)
// https://advances.realtimerendering.com/s2010/Kaplanyan-CryEngine3(SIGGRAPH%202010%20Advanced%20RealTime%20Rendering%20Course).pdf
vec3 encode24(vec3 v) {
	// Unsigned normal (handles most symmetry)
	vec3 vNormalUns = abs(v);
	// Get the major axis for our collapsed cubemap lookup
	float maxNAbs = max(vNormalUns.z, max(vNormalUns.x, vNormalUns.y));
	// Get the collapsed cubemap texture coordinates
	vec2 vTexCoord = vNormalUns.z < maxNAbs ? (vNormalUns.y < maxNAbs ? vNormalUns.yz : vNormalUns.xz) : vNormalUns.xy;
	vTexCoord /= maxNAbs;
	vTexCoord = vTexCoord.x < vTexCoord.y ? vTexCoord.yx : vTexCoord.xy;
	// Stretch:
	vTexCoord.y /= vTexCoord.x;
	float fFittingScale = texture(sampler2D(best_fit_normal_texture, SAMPLER_NEAREST_CLAMP), vTexCoord).r;
	// Make vector touch unit cube
	vec3 result = v / maxNAbs;
	// scale the normal to get the best fit
	result *= fFittingScale;
	return result;
}
#endif // MODE_RENDER_NORMAL_ROUGHNESS

#include "scene_forward_clustered_ssr_inc.glsl"

void fragment_shader(in SceneData scene_data) {
	uint instance_index = instance_index_interp;

#ifdef PREMUL_ALPHA_USED
	float premul_alpha = 1.0;
#endif // PREMUL_ALPHA_USED
	//lay out everything, whatever is unused is optimized away anyway
	vec3 vertex = vertex_interp;
#ifdef USE_MULTIVIEW
	vec3 eye_offset = scene_data.eye_offset[ViewIndex].xyz;
	vec3 view_highp = -normalize(vertex_interp - eye_offset);

	// UV in our combined frustum space is used for certain screen uv processes where it's
	// overkill to render separate left and right eye views
	vec2 combined_uv = (combined_projected.xy / combined_projected.w) * 0.5 + 0.5;
#else
	vec3 eye_offset = vec3(0.0, 0.0, 0.0);
	vec3 view_highp = -normalize(vertex_interp);
#endif
	vec3 albedo_highp = vec3(1.0);
	vec3 backlight = vec3(0.0);
	vec4 transmittance_color = vec4(0.0, 0.0, 0.0, 1.0);
	float transmittance_depth = 0.0;
	float transmittance_boost = 0.0;
	float metallic_highp = 0.0;
	float specular = 0.5;
	vec3 emission = vec3(0.0);
	float roughness_highp = 1.0;
	float rim = 0.0;
	float rim_tint = 0.0;
	float clearcoat = 0.0;
	float clearcoat_roughness = 0.0;
	float anisotropy = 0.0;
	vec2 anisotropy_flow = vec2(1.0, 0.0);
	vec3 energy_compensation = vec3(1.0);
	vec4 fog = vec4(0.0, 0.0, 0.0, 1.0);
	float ssr_confidence = 0.0;
	float persistent_ao = 1.0;
	vec4 reflection_debug = vec4(0.0, 0.0, 0.0, 1.0);
	vec4 specular_source = vec4(0.0);
	vec4 ambient_source = vec4(0.0);
#if defined(CUSTOM_RADIANCE_USED)
	vec4 custom_radiance = vec4(0.0);
#endif
#if defined(CUSTOM_IRRADIANCE_USED)
	vec4 custom_irradiance = vec4(0.0);
#endif
#if defined(INDIRECT_DIFFUSE_WEIGHT_USED)
	vec3 indirect_diffuse_weight = vec3(1.0);
#endif
#if defined(INDIRECT_SPECULAR_WEIGHT_USED)
	vec3 indirect_specular_weight = vec3(1.0);
#endif
#if defined(INDIRECT_COAT_USED)
	vec3 indirect_coat_weight = vec3(0.0);
	float indirect_coat_roughness = 0.0;
#endif
#if defined(INDIRECT_COAT_NORMAL_USED)
	vec3 indirect_coat_normal = vec3(0.0);
#endif
#if defined(DIRECT_DIFFUSE_WEIGHT_USED)
	vec3 direct_diffuse_weight = vec3(1.0);
#endif
	float emission_bounce_weight = 1.0;
	float temporal_reactive = 0.0;
#if defined(TEMPORAL_METADATA) || defined(TEMPORAL_METADATA_USED)
	float temporal_mask = sc_dithered_instance_fade() ? 1.0 : 0.0;
	float temporal_id = 0.0;
#endif

	float ao = 1.0;
	float ao_light_affect = 0.0;
	vec2 surfel_coverage = vec2(0.0);
	float gi_specular_share = 0.0;

	float alpha_highp = float(instances.data[instance_index].flags >> INSTANCE_FLAGS_FADE_SHIFT) / float(255.0);
	float dithered_fade_alpha = alpha_highp;
	bool fade_blended = sc_dithered_instance_fade() && bool(instances.data[instance_index].flags & INSTANCE_FLAGS_FADE_BLENDED);

#ifdef CLUSTER_DRAW
	alpha_highp = 1.0;
#else
	if (sc_dithered_instance_fade()) {
		alpha_highp = 1.0;
	}
#endif

#ifdef TANGENT_USED
	vec3 binormal = binormal_interp;
	vec3 tangent = tangent_interp;
#else
	vec3 binormal = vec3(0.0);
	vec3 tangent = vec3(0.0);
#endif

#ifdef NORMAL_USED
	vec3 normal_highp = normal_interp;
#if defined(DO_SIDE_CHECK)
	if (!SURFACE_FACES_CAMERA) {
		normal_highp = -normal_highp;
	}
#endif // DO_SIDE_CHECK
#endif // NORMAL_USED

#ifdef UV_USED
	vec2 uv = uv_interp;
#endif

#if defined(UV2_USED) || defined(USE_LIGHTMAP)
	vec2 uv2 = uv2_interp;
#endif

#if defined(COLOR_USED)
	vec4 color = color_interp;
#endif

#if defined(NORMAL_MAP_USED)

	vec3 normal_map = vec3(0.5);
#endif

#if defined(BENT_NORMAL_MAP_USED)
	vec3 bent_normal_vector = vec3(0.5);
	vec3 bent_normal_map = vec3(0.5);
#endif

	float normal_map_depth = 1.0;

	vec2 screen_uv = gl_FragCoord.xy * scene_data.screen_pixel_size;

	float sss_strength = 0.0;
	vec3 sss_radius = vec3(0.0);

#ifdef ALPHA_SCISSOR_USED
	float alpha_scissor_threshold = 1.0;
#endif // ALPHA_SCISSOR_USED

#ifdef ALPHA_HASH_USED
	float alpha_hash_scale = 1.0;
#endif // ALPHA_HASH_USED

#ifdef ALPHA_ANTIALIASING_EDGE_USED
	float alpha_antialiasing_edge = 0.0;
	vec2 alpha_texture_coordinate = vec2(0.0, 0.0);
#endif // ALPHA_ANTIALIASING_EDGE_USED

	mat4 inv_view_matrix = transpose(mat4(scene_data.inv_view_matrix[0],
			scene_data.inv_view_matrix[1],
			scene_data.inv_view_matrix[2],
			vec4(0.0, 0.0, 0.0, 1.0)));
	mat4 read_model_matrix = transpose(mat4(instances.data[instance_index].transform[0],
			instances.data[instance_index].transform[1],
			instances.data[instance_index].transform[2],
			vec4(0.0, 0.0, 0.0, 1.0)));

#ifdef LIGHT_VERTEX_USED
	vec3 light_vertex = vertex;
#endif //LIGHT_VERTEX_USED

	mat3 model_normal_matrix;
	if (bool(instances.data[instance_index].flags & INSTANCE_FLAGS_NON_UNIFORM_SCALE)) {
		model_normal_matrix = transpose(inverse(mat3(read_model_matrix)));
	} else {
		model_normal_matrix = mat3(read_model_matrix);
	}

	mat4 read_view_matrix = transpose(mat4(scene_data.view_matrix[0],
			scene_data.view_matrix[1],
			scene_data.view_matrix[2],
			vec4(0.0, 0.0, 0.0, 1.0)));
	vec2 read_viewport_size = scene_data.viewport_size;

#ifdef POINT_COORD_USED
#ifdef POINT_SIZE_USED
	vec2 point_coord;
	if (sc_emulate_point_size) {
		point_coord = point_coord_interp;
	} else {
		point_coord = gl_PointCoord;
	}
#else // !POINT_SIZE_USED
	vec2 point_coord = vec2(0.5);
#endif
#endif

	{
#CODE : FRAGMENT
	}

	if (sc_dithered_instance_fade() && !fade_blended && dithered_instance_fade_noise(gl_FragCoord.xy + vec2(scene_data_block.data.transition_frame * 5.588238)) >= dithered_fade_alpha) {
		discard;
	}

	float roughness = roughness_highp;
	float metallic = metallic_highp;
	vec3 albedo = albedo_highp;
	float alpha = alpha_highp;
#ifdef NORMAL_USED
	vec3 normal = normal_highp;
#endif

#ifdef LIGHT_TRANSMITTANCE_USED
	transmittance_color.a *= sss_strength;
#endif

#ifdef LIGHT_VERTEX_USED
	vertex = light_vertex;
#ifdef USE_MULTIVIEW
	vec3 view = -normalize(vertex - eye_offset);
#else
	vec3 view = -normalize(vertex);
#endif //USE_MULTIVIEW
#else
	vec3 view = view_highp;
#endif //LIGHT_VERTEX_USED

#ifdef NORMAL_USED
	vec3 geo_normal = normalize(normal);
#endif // NORMAL_USED
#ifdef INDIRECT_COAT_NORMAL_USED
	bool cc_custom = dot(indirect_coat_normal, indirect_coat_normal) > 0.0;
	vec3 cc_normal = cc_custom ? normalize(indirect_coat_normal) : geo_normal;
#define CLEARCOAT_NORMAL cc_normal
#ifdef INDIRECT_COAT_USED
#define INDIRECT_COAT_NORMAL_ACTIVE
#endif
#else
#define CLEARCOAT_NORMAL geo_normal
#endif

#ifndef USE_SHADOW_TO_OPACITY

#ifdef ALPHA_SCISSOR_USED
#ifdef MODE_RENDER_MATERIAL
	if (alpha < alpha_scissor_threshold) {
		alpha = 0.0;
	} else {
		alpha = 1.0;
	}
#else
	if (alpha < alpha_scissor_threshold) {
		discard;
	}
#endif // MODE_RENDER_MATERIAL
#endif // ALPHA_SCISSOR_USED

#if defined(UV_USED) || defined(STREAMING_LOD_USED)
#if defined(TEXTURE_STREAMING)
#if !defined(MODE_RENDER_DEPTH)
	if (sc_material_feedback()) {
		// Instance has materials which require feedback.
#if !defined(STREAMING_LOD_USED)
		vec2 uv_ddx = dFdx(uv_interp);
		vec2 uv_ddy = dFdy(uv_interp);
#endif

		if (!gl_HelperInvocation) {
#if defined(STREAMING_LOD_USED)
			// The shader supplied the level itself.
			float footprint_sq = streaming_footprint_sq_from_lod(streaming_lod);
#else
			// Calculate the mip level needed for the current fragment based on UV derivatives.
			float footprint_sq = streaming_footprint_sq(uv_ddx, uv_ddy);
#endif

			// Bitwise NOT inverts the ordering so that smaller footprint_sq (higher quality)
			// maps to larger uint values, allowing atomicMax with a 0-cleared buffer.
			uint required_mip = ~floatBitsToUint(footprint_sq);

			// Reduce atomic contention using subgroup operations.
			// Find maximum inverted mip level across all invocations in the subgroup, then only
			// one invocation performs the atomic write.
			// Right now this assumes all invocations will have the same instance index.
			// If that is not true then probably need a subgroupAllEqual check first + fallback.
			uint subgroup_max_mip = subgroupMax(required_mip);
			if (subgroupElect()) {
				const uint material_feedback_index = instances.data[instance_index].material_feedback_index;
				atomicMax(material_feedback.data[material_feedback_index], subgroup_max_mip);
			}
		}
	}
#endif // MODE_RENDER_DEPTH
#endif // TEXTURE_STREAMING
#endif // UV_USED || STREAMING_LOD_USED

// alpha hash can be used in unison with alpha antialiasing
#ifdef ALPHA_HASH_USED
	vec3 object_pos = (inverse(read_model_matrix) * inv_view_matrix * vec4(vertex, 1.0)).xyz;
#ifdef MODE_RENDER_MATERIAL
	if (alpha < compute_alpha_hash_threshold(object_pos, alpha_hash_scale)) {
		alpha = 0.0;
	} else {
		alpha = 1.0;
	}
#else
	if (alpha < compute_alpha_hash_threshold(object_pos, alpha_hash_scale)) {
		discard;
	}
#endif // MODE_RENDER_MATERIAL
#endif // ALPHA_HASH_USED

// If we are not edge antialiasing, we need to remove the output alpha channel from scissor and hash
#if (defined(ALPHA_SCISSOR_USED) || defined(ALPHA_HASH_USED)) && !defined(ALPHA_ANTIALIASING_EDGE_USED) && !defined(MODE_RENDER_MATERIAL)
	alpha = 1.0;
#endif

#ifdef ALPHA_ANTIALIASING_EDGE_USED
// If alpha scissor is used, we must further the edge threshold, otherwise we won't get any edge feather
#ifdef ALPHA_SCISSOR_USED
	alpha_antialiasing_edge = clamp(alpha_scissor_threshold + alpha_antialiasing_edge, 0.0, 1.0);
#endif
	alpha = compute_alpha_antialiasing_edge(alpha, alpha_texture_coordinate, alpha_antialiasing_edge);
#endif // ALPHA_ANTIALIASING_EDGE_USED

#ifdef MODE_RENDER_DEPTH
#if defined(USE_OPAQUE_PREPASS) || defined(ALPHA_ANTIALIASING_EDGE_USED)
	if (alpha < scene_data.opaque_prepass_threshold) {
		discard;
	}
#endif // USE_OPAQUE_PREPASS || ALPHA_ANTIALIASING_EDGE_USED
#endif // MODE_RENDER_DEPTH

#if defined(ALPHA_OUTPUT_USED) && !defined(BLEND_KEEPS_CLEAR_PIXELS) && !defined(DEPTH_DRAW_ALWAYS_USED) && !defined(STENCIL_WRITE_USED) && !defined(ALPHA_SCISSOR_USED) && !defined(ALPHA_HASH_USED) && !defined(MODE_RENDER_DEPTH) && !defined(MODE_RENDER_MATERIAL) && !defined(MODE_SEPARATE_SPECULAR)
	if (!fade_blended && max(alpha, 0.0) < float(uint(implementation_data.shading_flags) >> SHADING_FLAGS_CLEAR_ALPHA_SHIFT) / 65535.0) {
		discard;
	}
#endif

#endif // !USE_SHADOW_TO_OPACITY

#if defined(NORMAL_MAP_USED)
	normal_map.xy = normal_map.xy * 2.0 - 1.0;
	normal_map.z = sqrt(max(0.0, 1.0 - dot(normal_map.xy, normal_map.xy))); //always ignore Z, as it can be RG packed, Z may be pos/neg, etc.

	// Tangent-space transformation is performed using unnormalized TBN vectors, per MikkTSpace.
	// See: http://www.mikktspace.com/
	normal = normalize(mix(normal, tangent * normal_map.x + binormal * normal_map.y + normal * normal_map.z, normal_map_depth));
#elif defined(NORMAL_USED)
	normal = geo_normal;
#endif // NORMAL_MAP_USED

#ifdef BENT_NORMAL_MAP_USED
	bent_normal_map.xy = bent_normal_map.xy * 2.0 - 1.0;
	bent_normal_map.z = sqrt(max(0.0, 1.0 - dot(bent_normal_map.xy, bent_normal_map.xy)));

	bent_normal_vector = normalize(tangent * bent_normal_map.x + binormal * bent_normal_map.y + normal * bent_normal_map.z);
#endif

#ifdef LIGHT_ANISOTROPY_USED

	if (anisotropy > 0.01) {
		mat3 rot = mat3(normalize(tangent), normalize(binormal), normal);
		// Make local to space.
		tangent = normalize(rot * vec3(anisotropy_flow.x, anisotropy_flow.y, 0.0));
		binormal = normalize(rot * vec3(-anisotropy_flow.y, anisotropy_flow.x, 0.0));
	}

#endif

#ifdef ENABLE_CLIP_ALPHA
#ifdef MODE_RENDER_MATERIAL
	if (albedo.a < 0.99) {
		// Used for doublepass and shadowmapping.
		albedo.a = 0.0;
		alpha = 0.0;
	} else {
		albedo.a = 1.0;
		alpha = 1.0;
	}
#else
	if (albedo.a < 0.99) {
		//used for doublepass and shadowmapping
		discard;
	}
#endif // MODE_RENDER_MATERIAL
#endif

	/////////////////////// FOG //////////////////////
#ifndef MODE_RENDER_DEPTH

#ifndef FOG_DISABLED
#ifndef CUSTOM_FOG_USED
	// fog must be processed as early as possible and then packed.
	// to maximize VGPR usage
	// Draw "fixed" fog before volumetric fog to ensure volumetric fog can appear in front of the sky.

	if (bool(scene_data.flags & SCENE_DATA_FLAGS_USE_FOG)) {
		fog = fog_process(vertex);
		// Premultiply by opacity and convert opacity to transmittance to match volumetric fog.
		fog.rgb *= fog.a;
		fog.a = 1.0 - fog.a;
	}

	if (implementation_data.aerial_perspective_enabled) {
#ifdef USE_MULTIVIEW
		vec3 aerial_perspective_uvw = vec3(combined_uv, length(vertex) * implementation_data.aerial_perspective_inv_distance);
#else
		vec3 aerial_perspective_uvw = vec3(screen_uv, length(vertex) * implementation_data.aerial_perspective_inv_distance);
#endif
		vec4 aerial_perspective = textureLod(sampler3D(aerial_perspective_texture, SAMPLER_LINEAR_CLAMP), aerial_perspective_uvw, 0.0);
		float aerial_perspective_slices = implementation_data.aerial_perspective_slices > 0.0 ? implementation_data.aerial_perspective_slices : float(textureSize(sampler3D(aerial_perspective_texture, SAMPLER_LINEAR_CLAMP), 0).z);
		aerial_perspective = mix(vec4(0.0, 0.0, 0.0, 1.0), aerial_perspective, clamp(aerial_perspective_uvw.z * aerial_perspective_slices * 2.0, 0.0, 1.0));
		fog = vec4(aerial_perspective.rgb * implementation_data.aerial_perspective_exposure * fog.a + fog.rgb, aerial_perspective.a * fog.a);
	}

	if (implementation_data.volumetric_fog_enabled) {
#ifdef USE_MULTIVIEW
		vec4 volumetric_fog = volumetric_fog_process(combined_uv, -vertex.z);
#else
		vec4 volumetric_fog = volumetric_fog_process(screen_uv, -vertex.z);
#endif
		vec4 res = vec4(0.0);
		if (bool(scene_data.flags & SCENE_DATA_FLAGS_USE_FOG) || implementation_data.aerial_perspective_enabled) {
			//must use the full blending equation here to blend fogs
			if (sc_fog_use_legacy_blending()) {
				res.a = mix(0.0, fog.a, volumetric_fog.a);
				res.rgb = mix(volumetric_fog.rgb, fog.rgb, volumetric_fog.a);
			} else {
				res.a = fog.a * volumetric_fog.a;
				res.rgb = fog.rgb * volumetric_fog.a + volumetric_fog.rgb;
			}
		} else {
			res = volumetric_fog;
			if (sc_fog_use_legacy_blending()) {
				res.rgb *= 1.0 - res.a;
			}
		}
		fog = res;
	}
	if (!bool(implementation_data.shading_flags & SHADING_FLAGS_NO_WATER_FOG_MASK) && (fog.a < 1.0 || any(greaterThan(fog.rgb, vec3(0.0))))) {
#ifdef USE_MULTIVIEW
		float water_owns_fog = textureLod(sampler2DArray(water_fog_mask, SAMPLER_NEAREST_CLAMP), vec3(screen_uv, ViewIndex), 0.0).r;
#else
		float water_owns_fog = textureLod(sampler2DArray(water_fog_mask, SAMPLER_NEAREST_CLAMP), vec3(screen_uv, 0.0), 0.0).r;
#endif
		if (water_owns_fog > 0.5) {
			fog = vec4(0.0, 0.0, 0.0, 1.0);
		}
	}
#else
	// Premultiply by opacity and convert opacity to transmittance to match volumetric fog.
	fog.rgb *= fog.a;
	fog.a = 1.0 - fog.a;
#endif //!CUSTOM_FOG_USED

	uint fog_rg = packHalf2x16(fog.rg);
	uint fog_ba = packHalf2x16(fog.ba);

#endif //!FOG_DISABLED
#endif //!MODE_RENDER_DEPTH

	/////////////////////// DECALS ////////////////////////////////

#ifndef MODE_RENDER_DEPTH

#ifdef USE_MULTIVIEW
	uvec2 cluster_pos = uvec2(combined_uv.xy / scene_data.screen_pixel_size) >> implementation_data.cluster_shift;
#else
	uvec2 cluster_pos = uvec2(gl_FragCoord.xy) >> implementation_data.cluster_shift;
#endif
	uint cluster_offset = (implementation_data.cluster_width * cluster_pos.y + cluster_pos.x) * (implementation_data.max_cluster_element_count_div_32 + 32);

	uint cluster_z = uint(clamp((-vertex.z / scene_data.z_far) * 32.0, 0.0, 31.0));

	//used for interpolating anything cluster related
	vec3 vertex_ddx = dFdx(vertex);
	vec3 vertex_ddy = dFdy(vertex);

#ifdef DECAL_COVERAGE_TRACKED
	decal_coverage = 0.0;
	vec3 decal_base_albedo = albedo;
#endif

	if (bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_HAS_DECALS)) {

		uint cluster_decal_offset = cluster_offset + implementation_data.cluster_type_size * 3;

		uint item_min;
		uint item_max;
		uint item_from;
		uint item_to;

		cluster_get_item_range(cluster_decal_offset + implementation_data.max_cluster_element_count_div_32 + cluster_z, item_min, item_max, item_from, item_to);

		item_from = subgroupBroadcastFirst(subgroupMin(item_from));
		item_to = subgroupBroadcastFirst(subgroupMax(item_to));

		for (uint i = item_from; i < item_to; i++) {
			uint mask = cluster_buffer.data[cluster_decal_offset + i];
			mask &= cluster_get_range_clip_mask(i, item_min, item_max);

			uint merged_mask = subgroupBroadcastFirst(subgroupOr(mask));
			while (merged_mask != 0) {
				uint bit = findMSB(merged_mask);
				merged_mask &= ~(1u << bit);

				if (((1u << bit) & mask) == 0) { //do not process if not originally here
					continue;
				}

				uint decal_index = 32 * i + bit;

				if (!bool(decals.data[decal_index].mask & instances.data[instance_index].layer_mask)) {
					continue; //not masked
				}

				vec3 uv_local = (decals.data[decal_index].xform * vec4(vertex, 1.0)).xyz;
				if (any(lessThan(uv_local, vec3(0.0, -1.0, 0.0))) || any(greaterThan(uv_local, vec3(1.0)))) {
					continue; //out of decal
				}

				float fade = pow(1.0 - (uv_local.y > 0.0 ? uv_local.y : -uv_local.y), uv_local.y > 0.0 ? decals.data[decal_index].upper_fade : decals.data[decal_index].lower_fade);

				if (decals.data[decal_index].normal_fade > 0.0) {
					fade *= smoothstep(decals.data[decal_index].normal_fade, 1.0, dot(geo_normal, decals.data[decal_index].normal) * 0.5 + 0.5);
				}

				//we need ddx/ddy for mipmaps, so simulate them
				vec2 ddx = (decals.data[decal_index].xform * vec4(vertex_ddx, 0.0)).xz;
				vec2 ddy = (decals.data[decal_index].xform * vec4(vertex_ddy, 0.0)).xz;

				if (decals.data[decal_index].albedo_rect != vec4(0.0)) {
					//has albedo
					vec4 decal_albedo;
					if (sc_decal_use_mipmaps()) {
						decal_albedo = textureGrad(sampler2D(decal_atlas_srgb, decal_sampler), uv_local.xz * decals.data[decal_index].albedo_rect.zw + decals.data[decal_index].albedo_rect.xy, ddx * decals.data[decal_index].albedo_rect.zw, ddy * decals.data[decal_index].albedo_rect.zw);
					} else {
						decal_albedo = textureLod(sampler2D(decal_atlas_srgb, decal_sampler), uv_local.xz * decals.data[decal_index].albedo_rect.zw + decals.data[decal_index].albedo_rect.xy, 0.0);
					}
					decal_albedo *= decals.data[decal_index].modulate;
					decal_albedo.a *= fade;
					albedo = mix(albedo, decal_albedo.rgb, decal_albedo.a * decals.data[decal_index].albedo_mix);
#ifdef DECAL_COVERAGE_TRACKED
					decal_coverage = mix(decal_coverage, 1.0, decal_albedo.a);
#endif

					if (decals.data[decal_index].normal_rect != vec4(0.0)) {
						vec3 decal_normal;
						if (sc_decal_use_mipmaps()) {
							decal_normal = textureGrad(sampler2D(decal_atlas, decal_sampler), uv_local.xz * decals.data[decal_index].normal_rect.zw + decals.data[decal_index].normal_rect.xy, ddx * decals.data[decal_index].normal_rect.zw, ddy * decals.data[decal_index].normal_rect.zw).xyz;
						} else {
							decal_normal = textureLod(sampler2D(decal_atlas, decal_sampler), uv_local.xz * decals.data[decal_index].normal_rect.zw + decals.data[decal_index].normal_rect.xy, 0.0).xyz;
						}
						decal_normal.xy = decal_normal.xy * vec2(2.0, -2.0) - vec2(1.0, -1.0); //users prefer flipped y normal maps in most authoring software
						decal_normal.z = sqrt(max(0.0, 1.0 - dot(decal_normal.xy, decal_normal.xy)));
						//convert to view space, use xzy because y is up
						decal_normal = (decals.data[decal_index].normal_xform * decal_normal.xzy).xyz;

						normal = normalize(mix(normal, decal_normal, decal_albedo.a));
					}

					if (decals.data[decal_index].orm_rect != vec4(0.0)) {
						vec3 decal_orm;
						if (sc_decal_use_mipmaps()) {
							decal_orm = textureGrad(sampler2D(decal_atlas, decal_sampler), uv_local.xz * decals.data[decal_index].orm_rect.zw + decals.data[decal_index].orm_rect.xy, ddx * decals.data[decal_index].orm_rect.zw, ddy * decals.data[decal_index].orm_rect.zw).xyz;
						} else {
							decal_orm = textureLod(sampler2D(decal_atlas, decal_sampler), uv_local.xz * decals.data[decal_index].orm_rect.zw + decals.data[decal_index].orm_rect.xy, 0.0).xyz;
						}
						ao = mix(ao, decal_orm.r, decal_albedo.a);
						roughness = mix(roughness, decal_orm.g, decal_albedo.a);
						metallic = mix(metallic, decal_orm.b, decal_albedo.a);
					}
				}

				if (decals.data[decal_index].emission_rect != vec4(0.0)) {
					//emission is additive, so its independent from albedo
					if (sc_decal_use_mipmaps()) {
						emission += textureGrad(sampler2D(decal_atlas_srgb, decal_sampler), uv_local.xz * decals.data[decal_index].emission_rect.zw + decals.data[decal_index].emission_rect.xy, ddx * decals.data[decal_index].emission_rect.zw, ddy * decals.data[decal_index].emission_rect.zw).xyz * decals.data[decal_index].modulate.rgb * decals.data[decal_index].emission_energy * fade;
					} else {
						emission += textureLod(sampler2D(decal_atlas_srgb, decal_sampler), uv_local.xz * decals.data[decal_index].emission_rect.zw + decals.data[decal_index].emission_rect.xy, 0.0).xyz * decals.data[decal_index].modulate.rgb * decals.data[decal_index].emission_energy * fade;
					}
				}
			}
		}
	}

	//pack albedo until needed again, saves 2 VGPRs in the meantime

#endif //not render depth
	persistent_ao = ao;
	/////////////////////// LIGHTING //////////////////////////////

#ifdef NORMAL_USED
	if (bool(scene_data.flags & SCENE_DATA_FLAGS_USE_ROUGHNESS_LIMITER)) {
		//https://www.jp.square-enix.com/tech/library/pdf/ImprovedGeometricSpecularAA.pdf
		float roughness2 = roughness * roughness;
		vec3 dndu = dFdx(normal), dndv = dFdy(normal);
		float variance = scene_data.roughness_limiter_amount * (dot(dndu, dndu) + dot(dndv, dndv));
		float kernelRoughness2 = min(2.0 * variance, scene_data.roughness_limiter_limit); //limit effect
		float filteredRoughness2 = min(1.0, roughness2 + kernelRoughness2);
		roughness = sqrt(filteredRoughness2);

		// Reject very small roughness values. Lack of precision can collapse
		// roughness^4 to 0 in GGX specular equations and cause divisions by zero.
		if (roughness < 0.00000001) {
			roughness = 0.0;
		}
	}
#endif
	//apply energy conservation

	vec3 direct_specular_light = vec3(0.0, 0.0, 0.0);
	vec3 indirect_specular_light = vec3(0.0, 0.0, 0.0);
	vec3 diffuse_light = vec3(0.0, 0.0, 0.0);
	vec3 bounce_gi_light = vec3(0.0);
	vec3 ambient_light = vec3(0.0, 0.0, 0.0);
#ifdef MODE_REFLECTION_SOURCE
	vec3 source_specular_light = vec3(0.0);
	vec3 source_cc_specular_light = vec3(0.0);
#endif
#ifndef MODE_UNSHADED
	// Used in regular draw pass and when drawing SDFs for SDFGI and materials for VoxelGI.
	emission *= scene_data.emissive_exposure_normalization;
#endif

#if !defined(MODE_RENDER_DEPTH) && !defined(MODE_UNSHADED)

#ifndef AMBIENT_LIGHT_DISABLED
// Use bent normal for indirect lighting where possible
#ifdef BENT_NORMAL_MAP_USED
	vec3 indirect_normal = bent_normal_vector;
#else
	vec3 indirect_normal = normal;
#endif

	const bool reflect_sky = bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_REFLECT_SKY);
	const bool unified_lookup = bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_UNIFIED_LOOKUP);
	const bool horizon_geometric = bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_HORIZON_GEOMETRIC);
	const vec3 horizon_normal = horizon_geometric ? geo_normal : normal;
#if defined(INDIRECT_SPECULAR_WEIGHT_USED) && !defined(DIFFUSE_TOON)
	bool has_ind_spec = any(greaterThan(indirect_specular_weight, vec3(0.0))) || decal_coverage > 0.0;
#ifdef INDIRECT_COAT_USED
	has_ind_spec = has_ind_spec || any(greaterThan(indirect_coat_weight, vec3(0.0)));
#elif defined(LIGHT_CLEARCOAT_USED)
	has_ind_spec = has_ind_spec || clearcoat > 0.0;
#endif
	bool subgroup_has_ind_spec = subgroupBroadcastFirst(subgroupOr(uint(has_ind_spec))) != 0u;
#else
	const bool subgroup_has_ind_spec = true;
#endif
	if (subgroup_has_ind_spec && reflect_sky && bool(scene_data.flags & SCENE_DATA_FLAGS_USE_REFLECTION_CUBEMAP)) {
#ifdef LIGHT_ANISOTROPY_USED
		// https://google.github.io/filament/Filament.html#lighting/imagebasedlights/anisotropy
		vec3 anisotropic_direction = anisotropy >= 0.0 ? binormal : tangent;
		vec3 anisotropic_tangent = cross(anisotropic_direction, view);
		vec3 anisotropic_normal = cross(anisotropic_tangent, anisotropic_direction);
		vec3 bent_normal = normalize(mix(normal, anisotropic_normal, abs(anisotropy) * clamp(5.0 * roughness, 0.0, 1.0)));
		vec3 ref_vec = reflect(-view, bent_normal);
		ref_vec = mix(ref_vec, bent_normal, roughness * roughness);
#else
		vec3 ref_vec = reflect(-view, normal);
		ref_vec = mix(ref_vec, normal, roughness * roughness);
#endif

		float horizon = min(1.0 + dot(ref_vec, horizon_normal), 1.0);
		ref_vec = scene_data.radiance_inverse_xform * ref_vec;

#ifdef USE_RADIANCE_OCTMAP_ARRAY

		float roughness_lod, blend;

		blend = modf(sqrt(roughness) * MAX_ROUGHNESS_LOD, roughness_lod);

		float ref_lod = vec3_to_oct_lod(dFdx(ref_vec), dFdy(ref_vec), scene_data_block.data.radiance_pixel_size);
		vec2 ref_uv = vec3_to_oct_with_border(ref_vec, vec2(scene_data_block.data.radiance_border_size, 1.0 - scene_data_block.data.radiance_border_size * 2.0));
		vec3 indirect_sample_a = textureLod(sampler2DArray(radiance_octmap, DEFAULT_SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP), vec3(ref_uv, roughness_lod), ref_lod).rgb;
		if (blend > 0.0) {
			vec3 indirect_sample_b = textureLod(sampler2DArray(radiance_octmap, DEFAULT_SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP), vec3(ref_uv, roughness_lod + 1), ref_lod).rgb;
			indirect_specular_light = mix(indirect_sample_a, indirect_sample_b, blend);
		} else {
			indirect_specular_light = indirect_sample_a;
		}

#else
		float roughness_lod = sqrt(roughness) * MAX_ROUGHNESS_LOD;
		vec2 ref_uv = vec3_to_oct_with_border(ref_vec, vec2(scene_data_block.data.radiance_border_size, 1.0 - scene_data_block.data.radiance_border_size * 2.0));
		indirect_specular_light = textureLod(sampler2D(radiance_octmap, DEFAULT_SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP), ref_uv, roughness_lod).rgb;

#endif //USE_RADIANCE_OCTMAP_ARRAY
		indirect_specular_light *= scene_data.IBL_exposure_normalization;
		indirect_specular_light *= horizon * horizon;
		indirect_specular_light *= scene_data.ambient_light_color_energy.a;
	} else if (subgroup_has_ind_spec && reflect_sky && bool(scene_data.flags & SCENE_DATA_FLAGS_USE_REFLECTION_COLOR)) {
		indirect_specular_light = scene_data.reflection_color.rgb;
	}
	specular_source.x = float(reflect_sky && bool(scene_data.flags & (SCENE_DATA_FLAGS_USE_REFLECTION_CUBEMAP | SCENE_DATA_FLAGS_USE_REFLECTION_COLOR)));

#if defined(CUSTOM_RADIANCE_USED)
	indirect_specular_light = mix(indirect_specular_light, custom_radiance.rgb, custom_radiance.a);
	specular_source = mix(specular_source, vec4(1.0, 0.0, 0.0, 0.0), custom_radiance.a);
#endif

#ifndef USE_LIGHTMAP
	//lightmap overrides everything
	if (bool(scene_data.flags & SCENE_DATA_FLAGS_USE_AMBIENT_LIGHT)) {
		ambient_light = scene_data.ambient_light_color_energy.rgb;
		ambient_source.x = 1.0;

		if (bool(scene_data.flags & SCENE_DATA_FLAGS_USE_AMBIENT_CUBEMAP)) {
			vec3 ambient_dir = scene_data.radiance_inverse_xform * indirect_normal;
			vec3 cubemap_ambient;
			if (bool(scene_data.flags & SCENE_DATA_FLAGS_USE_AMBIENT_SKY_SH) && sky_sh.meta.z == 1u) {
				cubemap_ambient = sky_sh_ambient(ambient_dir);
			} else {
#ifdef USE_RADIANCE_OCTMAP_ARRAY
				float ambient_lod = vec3_to_oct_lod(dFdx(ambient_dir), dFdy(ambient_dir), scene_data_block.data.radiance_pixel_size);
				vec2 ambient_uv = vec3_to_oct_with_border(ambient_dir, vec2(scene_data_block.data.radiance_border_size, 1.0 - scene_data_block.data.radiance_border_size * 2.0));
				cubemap_ambient = textureLod(sampler2DArray(radiance_octmap, DEFAULT_SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP), vec3(ambient_uv, MAX_ROUGHNESS_LOD), ambient_lod).rgb;
#else
				float roughness_lod = MAX_ROUGHNESS_LOD;
				vec2 ambient_uv = vec3_to_oct_with_border(ambient_dir, vec2(scene_data_block.data.radiance_border_size, 1.0 - scene_data_block.data.radiance_border_size * 2.0));
				cubemap_ambient = textureLod(sampler2D(radiance_octmap, DEFAULT_SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP), ambient_uv, roughness_lod).rgb;
#endif //USE_RADIANCE_OCTMAP_ARRAY
			}
			cubemap_ambient *= scene_data.IBL_exposure_normalization;
			ambient_light = mix(ambient_light, cubemap_ambient * scene_data.ambient_light_color_energy.a, scene_data.ambient_color_sky_mix);
		}
	}
#endif // USE_LIGHTMAP
#if defined(CUSTOM_IRRADIANCE_USED)
	ambient_light = mix(ambient_light, custom_irradiance.rgb, custom_irradiance.a);
	ambient_source = mix(ambient_source, vec4(1.0, 0.0, 0.0, 0.0), custom_irradiance.a);
#endif

#ifdef LIGHT_CLEARCOAT_USED
#ifdef INDIRECT_COAT_USED
#define CLEARCOAT_IBL_ROUGHNESS indirect_coat_roughness
#define CLEARCOAT_IBL_BEND (indirect_coat_roughness * indirect_coat_roughness)
	bool has_coat = any(greaterThan(indirect_coat_weight, vec3(0.0))) && decal_coverage < 1.0;
#else
#define CLEARCOAT_IBL_ROUGHNESS mix(0.001, 0.1, clearcoat_roughness)
#define CLEARCOAT_IBL_BEND mix(0.001, 0.1, clearcoat_roughness)
	bool has_coat = clearcoat > 0.0;
#endif
	vec3 cc_specular_light = vec3(0.0);
	vec3 cc_ref_vec = vec3(0.0, 1.0, 0.0);
	float coat_match_fill = 1.0;
	float coat_match_ssr = 1.0;
	if (subgroupBroadcastFirst(subgroupOr(uint(has_coat))) != 0u) {
#ifdef INDIRECT_COAT_USED
		if (bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_COAT_MATCH)) {
			coat_match_fill = min(1.0, smoothstep(0.5, 1.0, CLEARCOAT_IBL_ROUGHNESS) / max(smoothstep(0.5, 1.0, roughness), 1e-3));
			const float coat_alpha2 = max(CLEARCOAT_IBL_ROUGHNESS * CLEARCOAT_IBL_ROUGHNESS, 0.01);
			const float base_alpha2 = max(roughness * roughness, 0.01);
			coat_match_ssr = smoothstep(0.5, 1.0, min(coat_alpha2 / base_alpha2, base_alpha2 / coat_alpha2));
			float coat_ground = smoothstep(0.0, 0.5, -dot(scene_data.inv_view_matrix[1].xyz, reflect(-view, CLEARCOAT_NORMAL)));
			coat_match_fill = mix(coat_match_fill, 1.0, coat_ground);
			coat_match_ssr = mix(coat_match_ssr, 1.0, coat_alpha2 > base_alpha2 ? 0.0 : coat_ground);
		}
		cc_ref_vec = mix(reflect(-view, CLEARCOAT_NORMAL), CLEARCOAT_NORMAL, CLEARCOAT_IBL_BEND);
#endif

		if (reflect_sky && bool(scene_data.flags & SCENE_DATA_FLAGS_USE_REFLECTION_CUBEMAP)) {
			cc_ref_vec = reflect(-view, CLEARCOAT_NORMAL);
			cc_ref_vec = mix(cc_ref_vec, CLEARCOAT_NORMAL, CLEARCOAT_IBL_BEND);

			vec3 cc_radiance_ref_vec = scene_data.radiance_inverse_xform * cc_ref_vec;
			float roughness_lod = sqrt(CLEARCOAT_IBL_ROUGHNESS) * MAX_ROUGHNESS_LOD;
#ifdef USE_RADIANCE_OCTMAP_ARRAY

			float lod, blend;
			blend = modf(roughness_lod, lod);

			float ref_lod = vec3_to_oct_lod(dFdx(cc_radiance_ref_vec), dFdy(cc_radiance_ref_vec), scene_data_block.data.radiance_pixel_size);
			vec2 ref_uv = vec3_to_oct_with_border(cc_radiance_ref_vec, vec2(scene_data_block.data.radiance_border_size, 1.0 - scene_data_block.data.radiance_border_size * 2.0));
			vec3 clearcoat_sample_a = textureLod(sampler2DArray(radiance_octmap, DEFAULT_SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP), vec3(ref_uv, lod), ref_lod).rgb;
			vec3 clearcoat_light;
			if (blend > 0.0) {
				vec3 clearcoat_sample_b = textureLod(sampler2DArray(radiance_octmap, DEFAULT_SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP), vec3(ref_uv, lod + 1), ref_lod).rgb;
				clearcoat_light = mix(clearcoat_sample_a, clearcoat_sample_b, blend);
			} else {
				clearcoat_light = clearcoat_sample_a;
			}

#else
			vec2 ref_uv = vec3_to_oct_with_border(cc_radiance_ref_vec, vec2(scene_data_block.data.radiance_border_size, 1.0 - scene_data_block.data.radiance_border_size * 2.0));
			vec3 clearcoat_light = textureLod(sampler2D(radiance_octmap, DEFAULT_SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP), ref_uv, roughness_lod).rgb;

#endif //USE_RADIANCE_OCTMAP_ARRAY
			cc_specular_light += clearcoat_light * scene_data.IBL_exposure_normalization * scene_data.ambient_light_color_energy.a;
			if (horizon_geometric) {
				float cc_horizon = min(1.0 + dot(cc_ref_vec, geo_normal), 1.0);
				cc_specular_light *= cc_horizon * cc_horizon;
			}
		} else if (reflect_sky && bool(scene_data.flags & SCENE_DATA_FLAGS_USE_REFLECTION_COLOR)) {
			cc_specular_light = scene_data.reflection_color.rgb;
		}
	}
#endif // LIGHT_CLEARCOAT_USED
#endif // !AMBIENT_LIGHT_DISABLED
#endif //!defined(MODE_RENDER_DEPTH) && !defined(MODE_UNSHADED)

	//radiance

/// GI ///
#if !defined(MODE_RENDER_DEPTH) && !defined(MODE_UNSHADED)
#ifndef AMBIENT_LIGHT_DISABLED
#ifdef USE_LIGHTMAP

	//lightmap
	if (bool(instances.data[instance_index].flags & INSTANCE_FLAGS_USE_LIGHTMAP_CAPTURE)) { //has lightmap capture
		uint index = instances.data[instance_index].gi_offset;

		// The world normal.
		vec3 wnormal = mat3(inv_view_matrix) * indirect_normal;

		// The SH coefficients used for evaluating diffuse data from SH probes.
		const float c[5] = float[](
				0.886227, // l0 				sqrt(1.0/(4.0*PI)) 	* PI
				1.023327, // l1 				sqrt(3.0/(4.0*PI)) 	* PI*2.0/3.0
				0.858086, // l2n2, l2n1, l2p1	sqrt(15.0/(4.0*PI)) * PI*1.0/4.0
				0.247708, // l20 				sqrt(5.0/(16.0*PI)) * PI*1.0/4.0
				0.429043 // l2p2 				sqrt(15.0/(16.0*PI))* PI*1.0/4.0
		);

		ambient_light += (c[0] * lightmap_captures.data[index].sh[0].rgb +
								 c[1] * lightmap_captures.data[index].sh[1].rgb * wnormal.y +
								 c[1] * lightmap_captures.data[index].sh[2].rgb * wnormal.z +
								 c[1] * lightmap_captures.data[index].sh[3].rgb * wnormal.x +
								 c[2] * lightmap_captures.data[index].sh[4].rgb * wnormal.x * wnormal.y +
								 c[2] * lightmap_captures.data[index].sh[5].rgb * wnormal.y * wnormal.z +
								 c[3] * lightmap_captures.data[index].sh[6].rgb * (3.0 * wnormal.z * wnormal.z - 1.0) +
								 c[2] * lightmap_captures.data[index].sh[7].rgb * wnormal.x * wnormal.z +
								 c[4] * lightmap_captures.data[index].sh[8].rgb * (wnormal.x * wnormal.x - wnormal.y * wnormal.y)) *
				scene_data.IBL_exposure_normalization;

	} else if (bool(instances.data[instance_index].flags & INSTANCE_FLAGS_USE_LIGHTMAP)) { // has actual lightmap
		bool uses_sh = bool(instances.data[instance_index].flags & INSTANCE_FLAGS_USE_SH_LIGHTMAP);
		uint ofs = instances.data[instance_index].gi_offset & 0xFFFF;
		uint slice = instances.data[instance_index].gi_offset >> 16;
		vec3 uvw;
		uvw.xy = uv2 * instances.data[instance_index].lightmap_uv_scale.zw + instances.data[instance_index].lightmap_uv_scale.xy;
		uvw.z = float(slice);

		if (uses_sh) {
			uvw.z *= 4.0; //SH textures use 4 times more data
			vec3 lm_light_l0;
			vec3 lm_light_l1n1;
			vec3 lm_light_l1_0;
			vec3 lm_light_l1p1;

			if (sc_use_lightmap_bicubic_filter()) {
				lm_light_l0 = texture_array_bicubic(lightmap_textures[ofs], uvw + vec3(0.0, 0.0, 0.0), lightmaps.data[ofs].light_texture_size).rgb;
				lm_light_l1n1 = (texture_array_bicubic(lightmap_textures[ofs], uvw + vec3(0.0, 0.0, 1.0), lightmaps.data[ofs].light_texture_size).rgb - vec3(0.5)) * 2.0;
				lm_light_l1_0 = (texture_array_bicubic(lightmap_textures[ofs], uvw + vec3(0.0, 0.0, 2.0), lightmaps.data[ofs].light_texture_size).rgb - vec3(0.5)) * 2.0;
				lm_light_l1p1 = (texture_array_bicubic(lightmap_textures[ofs], uvw + vec3(0.0, 0.0, 3.0), lightmaps.data[ofs].light_texture_size).rgb - vec3(0.5)) * 2.0;
			} else {
				lm_light_l0 = textureLod(sampler2DArray(lightmap_textures[ofs], SAMPLER_LINEAR_CLAMP), uvw + vec3(0.0, 0.0, 0.0), 0.0).rgb;
				lm_light_l1n1 = (textureLod(sampler2DArray(lightmap_textures[ofs], SAMPLER_LINEAR_CLAMP), uvw + vec3(0.0, 0.0, 1.0), 0.0).rgb - vec3(0.5)) * 2.0;
				lm_light_l1_0 = (textureLod(sampler2DArray(lightmap_textures[ofs], SAMPLER_LINEAR_CLAMP), uvw + vec3(0.0, 0.0, 2.0), 0.0).rgb - vec3(0.5)) * 2.0;
				lm_light_l1p1 = (textureLod(sampler2DArray(lightmap_textures[ofs], SAMPLER_LINEAR_CLAMP), uvw + vec3(0.0, 0.0, 3.0), 0.0).rgb - vec3(0.5)) * 2.0;
			}

			mat3 normal_xform = mat3(lightmaps.data[ofs].normal_xform_and_specular_intensity);
			vec3 n = normalize(normal_xform * indirect_normal);
			float en = lightmaps.data[ofs].exposure_normalization;

			vec3 sh_light = lm_light_l0;
			sh_light += lm_light_l0 * lm_light_l1n1 * n.y * 4.0;
			sh_light += lm_light_l0 * lm_light_l1_0 * n.z * 4.0;
			sh_light += lm_light_l0 * lm_light_l1p1 * n.x * 4.0;
			sh_light *= lightmaps.data[ofs].exposure_normalization;
			ambient_light += sh_light;

			if (sc_use_lightmap_specular()) {
				// fake specular light to create some direct light specular lobes for directional lightmaps.
				// https://media.contentapi.ea.com/content/dam/eacom/frostbite/files/gdc2018-precomputedgiobalilluminationinfrostbite.pdf (slides 66-71)
				const vec3 luminance_weights = vec3(0.2126, 0.7152, 0.0722);
				vec3 l1 = vec3(
						dot(lm_light_l0 * lm_light_l1p1, luminance_weights),
						dot(lm_light_l0 * lm_light_l1n1, luminance_weights),
						dot(lm_light_l0 * lm_light_l1_0, luminance_weights));
				float l1_len = length(l1);
				float l0_luminance = dot(lm_light_l0, luminance_weights);

				if (l1_len > 1e-5 && l0_luminance > 1e-5) {
					vec3 lightmap_direction = l1 / l1_len;
					vec3 L_view = normalize(lightmap_direction * normal_xform);
					float NdotL = max(dot(normal, L_view), 0.0);

					if (NdotL > 1e-4) {
						vec3 specular_lightmap_normal = normalize(normal_xform * normal);
						vec3 specular_irradiance = lm_light_l0;
						specular_irradiance += lm_light_l0 * lm_light_l1n1 * specular_lightmap_normal.y * 4.0;
						specular_irradiance += lm_light_l0 * lm_light_l1_0 * specular_lightmap_normal.z * 4.0;
						specular_irradiance += lm_light_l0 * lm_light_l1p1 * specular_lightmap_normal.x * 4.0;
						specular_irradiance *= lightmaps.data[ofs].exposure_normalization;
						vec3 specular_light_color = max(specular_irradiance, vec3(0.0)) / max(NdotL, 0.1);

						vec3 f0 = F0(metallic, specular, albedo);

						vec3 diffuse_light_discarded = diffuse_light;
						float directionality = clamp(l1_len / l0_luminance, 0.0, 1.0);
						float specular_intensity = directionality * lightmaps.data[ofs].normal_xform_and_specular_intensity[0][3] * 2.0;

						light_compute(normal, L_view, view, 0.0, specular_light_color, true, 1.0, f0, roughness, metallic, specular_intensity, albedo, alpha, screen_uv, energy_compensation,
#ifdef LIGHT_BACKLIGHT_USED
								backlight,
#endif
#ifdef LIGHT_TRANSMITTANCE_USED
								transmittance_color,
								transmittance_depth,
								transmittance_boost,
								0.0,
#endif
#ifdef LIGHT_RIM_USED
								rim, rim_tint,
#endif
#ifdef LIGHT_CLEARCOAT_USED
								clearcoat, clearcoat_roughness, CLEARCOAT_NORMAL,
#endif // LIGHT_CLEARCOAT_USED
#ifdef LIGHT_ANISOTROPY_USED
								binormal,
								tangent, anisotropy,
#endif
								diffuse_light_discarded,
								direct_specular_light);
					}
				}
			}

		} else {
			if (sc_use_lightmap_bicubic_filter()) {
				ambient_light += texture_array_bicubic(lightmap_textures[ofs], uvw, lightmaps.data[ofs].light_texture_size).rgb * lightmaps.data[ofs].exposure_normalization;
			} else {
				ambient_light += textureLod(sampler2DArray(lightmap_textures[ofs], SAMPLER_LINEAR_CLAMP), uvw, 0.0).rgb * lightmaps.data[ofs].exposure_normalization;
			}
		}
	}
	ambient_source.y = float(bool(instances.data[instance_index].flags & (INSTANCE_FLAGS_USE_LIGHTMAP_CAPTURE | INSTANCE_FLAGS_USE_LIGHTMAP)));
#else

	if (sc_use_forward_gi() && bool(instances.data[instance_index].flags & INSTANCE_FLAGS_USE_SDFGI)) { //has lightmap capture

		//make vertex orientation the world one, but still align to camera
		vec3 cam_pos = mat3(inv_view_matrix) * vertex;
		vec3 cam_normal = mat3(inv_view_matrix) * indirect_normal;
		vec3 cam_reflection = mat3(inv_view_matrix) * reflect(-view, indirect_normal);

		//apply y-mult
		cam_pos.y *= sdfgi.y_mult;
		cam_normal.y *= sdfgi.y_mult;
		cam_normal = normalize(cam_normal);
		cam_reflection.y *= sdfgi.y_mult;
		cam_normal = normalize(cam_normal);
		cam_reflection = normalize(cam_reflection);

		vec4 light_accum = vec4(0.0);
		float weight_accum = 0.0;

		vec4 light_blend_accum = vec4(0.0);
		float weight_blend_accum = 0.0;

		float blend = -1.0;

		// helper constants, compute once

		uint cascade = 0xFFFFFFFF;
		vec3 cascade_pos;
		vec3 cascade_normal;

		for (uint i = 0; i < sdfgi.max_cascades; i++) {
			cascade_pos = (cam_pos - sdfgi.cascades[i].position) * sdfgi.cascades[i].to_probe;

			if (any(lessThan(cascade_pos, vec3(0.0))) || any(greaterThanEqual(cascade_pos, sdfgi.cascade_probe_size))) {
				continue; //skip cascade
			}

			cascade = i;
			break;
		}

		if (cascade < SDFGI_MAX_CASCADES) {
			bool use_specular = true;
			float blend;
			vec3 diffuse, specular;
			sdfgi_process(cascade, cascade_pos, cam_pos, cam_normal, cam_reflection, use_specular, roughness, diffuse, specular, blend);
#ifdef INDIRECT_COAT_NORMAL_ACTIVE
			bool cc_split = cc_custom && dot(cc_normal, indirect_normal) < 0.99999;
			vec3 cam_cc_reflection = vec3(0.0);
			vec3 cc_specular = specular;
			if (cc_split) {
				cam_cc_reflection = mat3(inv_view_matrix) * reflect(-view, cc_normal);
				cam_cc_reflection.y *= sdfgi.y_mult;
				cam_cc_reflection = normalize(cam_cc_reflection);
				vec3 cc_diffuse;
				float cc_blend;
				sdfgi_process(cascade, cascade_pos, cam_pos, cam_normal, cam_cc_reflection, true, indirect_coat_roughness, cc_diffuse, cc_specular, cc_blend);
			}
#endif

			if (blend > 0.0) {
				//blend
				if (cascade == sdfgi.max_cascades - 1) {
					diffuse = mix(diffuse, ambient_light, blend);
					if (use_specular) {
						indirect_specular_light = mix(specular, indirect_specular_light, blend);
					}
				} else {
					vec3 diffuse2, specular2;
					float blend2;
					cascade_pos = (cam_pos - sdfgi.cascades[cascade + 1].position) * sdfgi.cascades[cascade + 1].to_probe;
					sdfgi_process(cascade + 1, cascade_pos, cam_pos, cam_normal, cam_reflection, use_specular, roughness, diffuse2, specular2, blend2);
#ifdef INDIRECT_COAT_NORMAL_ACTIVE
					if (cc_split) {
						vec3 cc_diffuse2, cc_specular2;
						float cc_blend2;
						sdfgi_process(cascade + 1, cascade_pos, cam_pos, cam_normal, cam_cc_reflection, true, indirect_coat_roughness, cc_diffuse2, cc_specular2, cc_blend2);
						cc_specular = mix(cc_specular, cc_specular2, blend);
					} else {
						cc_specular = mix(specular, specular2, blend);
					}
#endif
					diffuse = mix(diffuse, diffuse2, blend);
					if (use_specular) {
						specular = mix(specular, specular2, blend);
					}
				}
			}

			ambient_light = diffuse;
			ambient_source = vec4(0.0, 1.0, 0.0, 0.0);
			if (use_specular) {
				indirect_specular_light = specular;
				specular_source = vec4(0.0, 1.0, 0.0, 0.0);
#if defined(INDIRECT_COAT_USED) && !defined(AMBIENT_LIGHT_DISABLED)
#ifdef INDIRECT_COAT_NORMAL_ACTIVE
				cc_specular_light = cc_specular;
#else
				cc_specular_light = specular;
#endif
#endif
			}
		}
	}

	if (sc_use_forward_gi() && bool(instances.data[instance_index].flags & INSTANCE_FLAGS_USE_VOXEL_GI)) { // process voxel_gi_instances
		uint index1 = instances.data[instance_index].gi_offset & 0xFFFF;
		// Make vertex orientation the world one, but still align to camera.
		vec3 cam_pos = mat3(inv_view_matrix) * vertex;
		vec3 cam_normal = mat3(inv_view_matrix) * indirect_normal;
		vec3 ref_vec = mat3(inv_view_matrix) * normalize(reflect(-view, indirect_normal));

		//find arbitrary tangent and bitangent, then build a matrix
		vec3 v0 = abs(cam_normal.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0);
		vec3 tangent = normalize(cross(v0, cam_normal));
		vec3 bitangent = normalize(cross(tangent, cam_normal));
		mat3 normal_mat = mat3(tangent, bitangent, cam_normal);

		vec4 amb_accum = vec4(0.0);
		vec4 spec_accum = vec4(0.0);
		uint index2 = instances.data[instance_index].gi_offset >> 16;
#ifdef VOXEL_GI_ENVIRONMENT_WEIGHT
		float environment_weight = 0.0;
		voxel_gi_compute(index1, cam_pos, cam_normal, ref_vec, normal_mat, roughness * roughness, ambient_light, indirect_specular_light, spec_accum, amb_accum, environment_weight);
		if (index2 != 0xFFFF) {
			voxel_gi_compute(index2, cam_pos, cam_normal, ref_vec, normal_mat, roughness * roughness, ambient_light, indirect_specular_light, spec_accum, amb_accum, environment_weight);
		}
#else
		voxel_gi_compute(index1, cam_pos, cam_normal, ref_vec, normal_mat, roughness * roughness, ambient_light, indirect_specular_light, spec_accum, amb_accum);

		if (index2 != 0xFFFF) {
			voxel_gi_compute(index2, cam_pos, cam_normal, ref_vec, normal_mat, roughness * roughness, ambient_light, indirect_specular_light, spec_accum, amb_accum);
		}
#endif

		if (amb_accum.a > 0.0) {
			amb_accum.rgb /= amb_accum.a;
		}

#ifdef INDIRECT_COAT_NORMAL_ACTIVE
		if (cc_custom && dot(cc_normal, indirect_normal) < 0.99999) {
			vec3 cc_ref_world = mat3(inv_view_matrix) * normalize(reflect(-view, cc_normal));
			vec4 cc_spec_accum = vec4(0.0);
			float cc_environment_weight = 0.0;
			vec3 cc_environment = cc_specular_light - indirect_specular_light;
			voxel_gi_coat_compute(index1, cam_pos, cam_normal, cc_ref_world, indirect_coat_roughness * indirect_coat_roughness, indirect_specular_light, cc_spec_accum, cc_environment_weight);
			if (index2 != 0xFFFF) {
				voxel_gi_coat_compute(index2, cam_pos, cam_normal, cc_ref_world, indirect_coat_roughness * indirect_coat_roughness, indirect_specular_light, cc_spec_accum, cc_environment_weight);
			}
			if (cc_spec_accum.a > 0.0) {
				cc_specular_light = cc_spec_accum.rgb / cc_spec_accum.a + cc_environment * (cc_environment_weight / cc_spec_accum.a);
			} else {
				cc_specular_light = cc_spec_accum.rgb;
			}
			if (spec_accum.a > 0.0) {
				spec_accum.rgb /= spec_accum.a;
			}
		} else
#endif
		{
#ifdef VOXEL_GI_ENVIRONMENT_WEIGHT
			vec3 cc_environment = cc_specular_light - indirect_specular_light;
#endif
			if (spec_accum.a > 0.0) {
				spec_accum.rgb /= spec_accum.a;
#ifdef VOXEL_GI_ENVIRONMENT_WEIGHT
				cc_specular_light = spec_accum.rgb + cc_environment * (environment_weight / spec_accum.a);
			} else {
				cc_specular_light = spec_accum.rgb;
#endif
			}
		}

		indirect_specular_light = spec_accum.rgb;
		ambient_light = amb_accum.rgb;
		specular_source = vec4(0.0, 1.0, 0.0, 0.0);
		ambient_source = specular_source;
	}

	if (!sc_use_forward_gi() && bool(instances.data[instance_index].flags & INSTANCE_FLAGS_USE_GI_BUFFERS)) { //use GI buffers

		vec2 coord;

		if (implementation_data.gi_upscale_for_msaa) {
			vec2 base_coord = screen_uv;
			vec2 closest_coord = base_coord;
#ifdef USE_MULTIVIEW
			float closest_ang = dot(indirect_normal, normalize(textureLod(sampler2DArray(normal_roughness_buffer, SAMPLER_LINEAR_CLAMP), vec3(base_coord, ViewIndex), 0.0).xyz * 2.0 - 1.0));
#else // USE_MULTIVIEW
			float closest_ang = dot(indirect_normal, normalize(textureLod(sampler2D(normal_roughness_buffer, SAMPLER_LINEAR_CLAMP), base_coord, 0.0).xyz * 2.0 - 1.0));
#endif // USE_MULTIVIEW

			for (int i = 0; i < 4; i++) {
				const vec2 neighbors[4] = vec2[](vec2(-1, 0), vec2(1, 0), vec2(0, -1), vec2(0, 1));
				vec2 neighbour_coord = base_coord + neighbors[i] * scene_data.screen_pixel_size;
#ifdef USE_MULTIVIEW
				float neighbour_ang = dot(indirect_normal, normalize(textureLod(sampler2DArray(normal_roughness_buffer, SAMPLER_LINEAR_CLAMP), vec3(neighbour_coord, ViewIndex), 0.0).xyz * 2.0 - 1.0));
#else // USE_MULTIVIEW
				float neighbour_ang = dot(indirect_normal, normalize(textureLod(sampler2D(normal_roughness_buffer, SAMPLER_LINEAR_CLAMP), neighbour_coord, 0.0).xyz * 2.0 - 1.0));
#endif // USE_MULTIVIEW
				if (neighbour_ang > closest_ang) {
					closest_ang = neighbour_ang;
					closest_coord = neighbour_coord;
				}
			}

			coord = closest_coord;

		} else {
			coord = screen_uv;
		}

#ifdef USE_MULTIVIEW
		vec4 buffer_ambient = textureLod(sampler2DArray(ambient_buffer, SAMPLER_LINEAR_CLAMP), vec3(coord, ViewIndex), 0.0);
		vec4 buffer_reflection = textureLod(sampler2DArray(reflection_buffer, SAMPLER_LINEAR_CLAMP), vec3(coord, ViewIndex), 0.0);
		surfel_coverage = textureLod(sampler2DArray(surfel_coverage_buffer, SAMPLER_LINEAR_CLAMP), vec3(coord, ViewIndex), 0.0).rg;
#else // USE_MULTIVIEW
		vec4 buffer_ambient = textureLod(sampler2D(ambient_buffer, SAMPLER_LINEAR_CLAMP), coord, 0.0);
		vec4 buffer_reflection = textureLod(sampler2D(reflection_buffer, SAMPLER_LINEAR_CLAMP), coord, 0.0);
		surfel_coverage = textureLod(sampler2D(surfel_coverage_buffer, SAMPLER_LINEAR_CLAMP), coord, 0.0).rg;
#endif // USE_MULTIVIEW

		ambient_light = mix(ambient_light, buffer_ambient.rgb, buffer_ambient.a);
		bounce_gi_light = buffer_ambient.rgb * buffer_ambient.a;
		const bool fill_blocked = bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_BLEND_FILL_SKIP) && bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_TRANSPARENT_PASS);
		const float gi_fill_alpha = bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_REFLECT_GI_FILL) && !fill_blocked ? buffer_reflection.a : 0.0;
		indirect_specular_light = mix(indirect_specular_light, buffer_reflection.rgb, gi_fill_alpha);
		gi_specular_share = gi_fill_alpha;
		ambient_source = mix(ambient_source, vec4(0.0, 1.0, 0.0, 0.0), buffer_ambient.a);
		specular_source = mix(specular_source, vec4(0.0, 1.0, 0.0, 0.0), gi_fill_alpha);
#if defined(INDIRECT_COAT_USED) && !defined(AMBIENT_LIGHT_DISABLED)
		cc_specular_light = mix(cc_specular_light, buffer_reflection.rgb, gi_fill_alpha * coat_match_fill);
#endif
	}
#endif // !USE_LIGHTMAP

	float ambient_ao = ao;
	if (bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_USE_SSAO)) {
#ifdef USE_MULTIVIEW
		float ssao = texture(sampler2DArray(ao_buffer, SAMPLER_LINEAR_CLAMP), vec3(screen_uv, ViewIndex)).r;
#else
		float ssao = texture(sampler2D(ao_buffer, SAMPLER_LINEAR_CLAMP), screen_uv).r;
#endif
		ambient_ao = min(ao, mix(ssao, 1.0, surfel_coverage.x));
		ao = min(ao, ssao);
		ao_light_affect = mix(ao_light_affect, max(ao_light_affect, implementation_data.ssao_light_affect), implementation_data.ssao_ao_affect);
	}

	const vec3 ibl_specular_light = indirect_specular_light;
	float ibl_probe_share = 1.0;
#if defined(INDIRECT_COAT_USED) || defined(LIGHT_CLEARCOAT_USED)
	const vec3 cc_ibl_specular_light = cc_specular_light;
	float cc_ibl_probe_share = 1.0;
#endif
	if (bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_HAS_REFLECTION_PROBES)) {

		vec4 reflection_accum = vec4(0.0, 0.0, 0.0, 0.0);
		vec4 ambient_accum = vec4(0.0, 0.0, 0.0, 0.0);
#ifdef LIGHT_CLEARCOAT_USED
		vec4 cc_reflection_accum = vec4(0.0, 0.0, 0.0, 0.0);
#endif

		uint cluster_reflection_offset = cluster_offset + implementation_data.cluster_type_size * 4;

		uint item_min;
		uint item_max;
		uint item_from;
		uint item_to;

		cluster_get_item_range(cluster_reflection_offset + implementation_data.max_cluster_element_count_div_32 + cluster_z, item_min, item_max, item_from, item_to);

		item_from = subgroupBroadcastFirst(subgroupMin(item_from));
		item_to = subgroupBroadcastFirst(subgroupMax(item_to));

		if (item_from < item_to) {
#ifdef LIGHT_ANISOTROPY_USED
			// https://google.github.io/filament/Filament.html#lighting/imagebasedlights/anisotropy
			vec3 anisotropic_direction = anisotropy >= 0.0 ? binormal : tangent;
			vec3 anisotropic_tangent = cross(anisotropic_direction, view);
			vec3 anisotropic_normal = cross(anisotropic_tangent, anisotropic_direction);
			vec3 bent_normal = normalize(mix(normal, anisotropic_normal, abs(anisotropy) * clamp(5.0 * roughness, 0.0, 1.0)));
#else
			vec3 bent_normal = normal;
#endif
			vec3 ref_vec = normalize(reflect(-view, bent_normal));
			// Interpolate between mirror and rough reflection by using linear_roughness * linear_roughness.
			ref_vec = mix(ref_vec, bent_normal, unified_lookup ? roughness * roughness : roughness * roughness * roughness * roughness);

			for (uint i = item_from; i < item_to; i++) {
				uint mask = cluster_buffer.data[cluster_reflection_offset + i];
				mask &= cluster_get_range_clip_mask(i, item_min, item_max);

				uint merged_mask = subgroupBroadcastFirst(subgroupOr(mask));
				while (merged_mask != 0) {
					uint bit = findMSB(merged_mask);
					merged_mask &= ~(1u << bit);

					if (((1u << bit) & mask) == 0) { //do not process if not originally here
						continue;
					}

					uint reflection_index = 32 * i + bit;

					if (!bool(reflections.data[reflection_index].mask & instances.data[instance_index].layer_mask)) {
						continue; //not masked
					}

#ifndef LIGHT_CLEARCOAT_USED
					if (reflection_accum.a >= 1.0 && ambient_accum.a >= 1.0) {
						break;
					}
#else
					if (reflection_accum.a >= 1.0 && cc_reflection_accum.a >= 1.0 && ambient_accum.a >= 1.0) {
						break;
					}
#endif // LIGHT_CLEARCOAT_USED

					reflection_process(reflection_index, vertex, ref_vec, normal, roughness, ambient_light,
#ifdef LIGHT_CLEARCOAT_USED
							cc_ref_vec, CLEARCOAT_IBL_ROUGHNESS, cc_reflection_accum,
#endif
							ambient_accum, reflection_accum);
				}
			}

			if (!bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_REFLECT_PROBES)) {
				reflection_accum = vec4(0.0);
#ifdef LIGHT_CLEARCOAT_USED
				cc_reflection_accum = vec4(0.0);
#endif
			}

			if (unified_lookup || horizon_geometric) {
				float probe_horizon = min(1.0 + dot(ref_vec, horizon_normal), 1.0);
				reflection_accum.rgb *= probe_horizon * probe_horizon;
			}
#ifdef LIGHT_CLEARCOAT_USED
			if (horizon_geometric) {
				float cc_probe_horizon = min(1.0 + dot(cc_ref_vec, geo_normal), 1.0);
				cc_reflection_accum.rgb *= cc_probe_horizon * cc_probe_horizon;
			}
#endif

			if (ambient_accum.a < 1.0) {
				ambient_accum.rgb = ambient_light * (1.0 - ambient_accum.a) + ambient_accum.rgb;
			}

			if (reflection_accum.a < 1.0) {
				reflection_accum.rgb = indirect_specular_light * (1.0 - reflection_accum.a) + reflection_accum.rgb;
			}

#ifdef LIGHT_CLEARCOAT_USED
			if (cc_reflection_accum.a < 1.0) {
				cc_reflection_accum.rgb = cc_specular_light * (1.0 - cc_reflection_accum.a) + cc_reflection_accum.rgb;
			}
#endif

			if (reflection_accum.a > 0.0) {
				indirect_specular_light = reflection_accum.rgb;
				ibl_probe_share = max(1.0 - reflection_accum.a, 0.0);
			}
			specular_source = specular_source * (1.0 - float(reflection_accum.a)) + vec4(0.0, 0.0, reflection_accum.a, 0.0);
			gi_specular_share *= max(1.0 - reflection_accum.a, 0.0);

#ifdef LIGHT_CLEARCOAT_USED
			if (cc_reflection_accum.a > 0.0) {
				cc_specular_light = cc_reflection_accum.rgb;
				cc_ibl_probe_share = max(1.0 - cc_reflection_accum.a, 0.0);
			}
#endif

#if !defined(USE_LIGHTMAP)
			if (ambient_accum.a > 0.0) {
				ambient_light = ambient_accum.rgb;
			}
			ambient_source = ambient_source * (1.0 - float(ambient_accum.a)) + vec4(0.0, 0.0, ambient_accum.a, 0.0);
#endif
		}
	}
	float specular_ao = mix(ao, ambient_ao, gi_specular_share);

	//finalize ambient light here
	{
		float ambient_occlusion = ambient_ao;
		vec4 ssil = vec4(0.0);
		if (bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_USE_SSIL)) {
#ifdef USE_MULTIVIEW
			ssil = textureLod(sampler2DArray(ssil_buffer, SAMPLER_LINEAR_CLAMP), vec3(screen_uv, ViewIndex), 0.0);
#else
			ssil = textureLod(sampler2D(ssil_buffer, SAMPLER_LINEAR_CLAMP), screen_uv, 0.0);
#endif
			ssil.rgb = max(ssil.rgb, vec3(0.0));
			ambient_occlusion = min(ambient_ao, mix(1.0 - ssil.a, 1.0, ambient_source.y));
		}
		const bool lighting_sources = bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_LIGHTING_SOURCES);
		const bool reflect_spec_occ = bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_REFLECT_SPECULAR_OCCLUSION);
		const bool use_bent_normals = bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_USE_BENT_NORMALS);
		const float final_ao = lighting_sources ? ambient_occlusion : ambient_ao;
#if !defined(BENT_NORMAL_MAP_USED) && !defined(SPECULAR_OCCLUSION_COMBINED) && !defined(SPECULAR_OCCLUSION_DISABLED)
		vec3 spec_occ_ambient_light = ambient_light;
#endif
#ifdef MULTI_BOUNCE_OCCLUSION_ENABLED
		{
			vec3 a = vec3(2.0404) * albedo - vec3(0.3324);
			vec3 b = vec3(-4.7951) * albedo + vec3(0.6417);
			vec3 c = vec3(2.7552) * albedo + vec3(0.6903);
			vec3 x = vec3(final_ao);
			ambient_light *= max(x, ((x * a + b) * x + c) * x);
#if !defined(BENT_NORMAL_MAP_USED) && !defined(SPECULAR_OCCLUSION_COMBINED) && !defined(SPECULAR_OCCLUSION_DISABLED)
			if (reflect_spec_occ && !use_bent_normals && !(bool(scene_data.flags & SCENE_DATA_FLAGS_USE_PHYSICAL_LIGHT_UNITS) && lighting_sources)) {
				vec3 x0 = vec3(ambient_ao);
				spec_occ_ambient_light *= max(x0, ((x0 * a + b) * x0 + c) * x0);
			}
#endif
		}
#else
#if !defined(BENT_NORMAL_MAP_USED) && !defined(SPECULAR_OCCLUSION_COMBINED) && !defined(SPECULAR_OCCLUSION_DISABLED)
		spec_occ_ambient_light *= ambient_ao;
#endif
		ambient_light *= final_ao;
#endif
#if !defined(SPECULAR_OCCLUSION_DISABLED) || defined(SPECULAR_OCCLUSION_COMBINED)
		if (reflect_spec_occ) {
#ifdef BENT_NORMAL_MAP_USED
			float specular_occlusion = specular_occlusion_cone(specular_ao, roughness, bent_normal_vector, reflect(-view, normal));
			indirect_specular_light -= ibl_specular_light * ibl_probe_share * (1.0 - specular_occlusion);
			if (sc_debug_lighting_component() != 0u) {
				reflection_debug.w = specular_occlusion;
			}
#if defined(INDIRECT_COAT_USED) && !defined(AMBIENT_LIGHT_DISABLED)
#ifdef INDIRECT_COAT_NORMAL_ACTIVE
			cc_specular_light -= cc_ibl_specular_light * cc_ibl_probe_share * (1.0 - (cc_custom ? specular_occlusion_cone(specular_ao, indirect_coat_roughness, bent_normal_vector, reflect(-view, cc_normal)) : specular_occlusion));
#else
			cc_specular_light -= cc_ibl_specular_light * cc_ibl_probe_share * (1.0 - specular_occlusion);
#endif
#endif
#else // BENT_NORMAL_MAP_USED
			float specular_occlusion;
#if defined(INDIRECT_COAT_USED) && !defined(AMBIENT_LIGHT_DISABLED)
			float cc_specular_occlusion;
#endif
			if (use_bent_normals) {
#ifdef USE_MULTIVIEW
				vec3 occlusion_bent_normal = textureLod(sampler2DArray(gtao_bent_normal_buffer, SAMPLER_LINEAR_CLAMP), vec3(screen_uv, ViewIndex), 0.0).xyz * 2.0 - 1.0;
#else
				vec3 occlusion_bent_normal = textureLod(sampler2D(gtao_bent_normal_buffer, SAMPLER_LINEAR_CLAMP), screen_uv, 0.0).xyz * 2.0 - 1.0;
#endif
				occlusion_bent_normal = dot(occlusion_bent_normal, occlusion_bent_normal) > 0.0 ? normalize(occlusion_bent_normal) : normal;
				specular_occlusion = specular_occlusion_cone(specular_ao, roughness, occlusion_bent_normal, reflect(-view, normal));
#if defined(INDIRECT_COAT_USED) && !defined(AMBIENT_LIGHT_DISABLED)
				cc_specular_occlusion = specular_occlusion;
				if (has_coat) {
#ifdef SPECULAR_OCCLUSION_COMBINED
					cc_specular_occlusion = specular_occlusion_cone(specular_ao, indirect_coat_roughness, occlusion_bent_normal, reflect(-view, CLEARCOAT_NORMAL));
#elif defined(INDIRECT_COAT_NORMAL_ACTIVE)
					if (cc_custom) {
						cc_specular_occlusion = specular_occlusion_cone(specular_ao, indirect_coat_roughness, occlusion_bent_normal, reflect(-view, cc_normal));
					}
#endif
				}
#endif
			} else {
#ifdef SPECULAR_OCCLUSION_COMBINED
				specular_occlusion = specular_occlusion_lagarde(clamp(dot(normal, view), 0.0, 1.0), specular_ao, roughness * roughness);
#if defined(INDIRECT_COAT_USED) && !defined(AMBIENT_LIGHT_DISABLED)
				cc_specular_occlusion = has_coat ? specular_occlusion_lagarde(clamp(dot(CLEARCOAT_NORMAL, view), 0.0, 1.0), specular_ao, indirect_coat_roughness * indirect_coat_roughness) : specular_occlusion;
#endif
#else
				if (bool(scene_data.flags & SCENE_DATA_FLAGS_USE_PHYSICAL_LIGHT_UNITS) && lighting_sources) {
					specular_occlusion = 1.0;
				} else {
					specular_occlusion = (spec_occ_ambient_light.r * 0.3 + spec_occ_ambient_light.g * 0.59 + spec_occ_ambient_light.b * 0.11) * 2.0;
					specular_occlusion = min(specular_occlusion * 4.0, 1.0);
					float reflective_f = (1.0 - roughness) * metallic;
					specular_occlusion = max(min(reflective_f * specular_occlusion * 10.0, 1.0), specular_occlusion);
				}
#if defined(INDIRECT_COAT_USED) && !defined(AMBIENT_LIGHT_DISABLED)
				cc_specular_occlusion = specular_occlusion;
#endif
#endif
			}
			indirect_specular_light -= ibl_specular_light * ibl_probe_share * (1.0 - specular_occlusion);
			if (sc_debug_lighting_component() != 0u) {
				reflection_debug.w = specular_occlusion;
			}
#if defined(INDIRECT_COAT_USED) && !defined(AMBIENT_LIGHT_DISABLED)
			if (has_coat) {
#if defined(SPECULAR_OCCLUSION_COMBINED) || defined(INDIRECT_COAT_NORMAL_ACTIVE)
				cc_specular_light -= cc_ibl_specular_light * cc_ibl_probe_share * (1.0 - cc_specular_occlusion);
#else
				cc_specular_light -= cc_ibl_specular_light * cc_ibl_probe_share * (1.0 - specular_occlusion);
#endif
			}
#endif
#endif
		}
#endif
#ifdef INDIRECT_DIFFUSE_WEIGHT_USED
		vec3 ambient_weight = indirect_diffuse_weight * (1.0 - decal_coverage) + (albedo.rgb - decal_base_albedo * (1.0 - decal_coverage)) * (1.0 - metallic);
#else
		vec3 ambient_weight = albedo.rgb;
#endif
		ambient_light *= ambient_weight;

		if (bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_USE_SSIL)) {
			ambient_light *= lighting_sources ? 1.0 : mix(1.0 - ssil.a, 1.0, ambient_source.y);
			ambient_light += ssil.rgb * ambient_weight;
			if (sc_debug_lighting_component() != 0u) {
				float ssil_share = dot(ssil.rgb * ambient_weight, vec3(0.2126, 0.7152, 0.0722)) / max(dot(ambient_light, vec3(0.2126, 0.7152, 0.0722)), 1e-6);
				ambient_source = ambient_source * (1.0 - ssil_share) + vec4(0.0, 0.0, 0.0, ssil_share);
			}
		}

#ifdef MODE_REFLECTION_SOURCE
		source_specular_light = indirect_specular_light;
#if defined(INDIRECT_COAT_USED)
		source_cc_specular_light = cc_specular_light;
#endif
#endif

		if (sc_debug_lighting_component() != 0u) {
			reflection_debug.xyz = specular_source.xyz;
		}

		//process ssr
		const bool transparent_ssr = bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_TRANSPARENT_SSR);
		if ((bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_USE_SSR) || transparent_ssr) && bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_REFLECT_SSR)) {
			vec4 ssr = vec4(0.0);
			if (transparent_ssr) {
				if (roughness < 0.7) {
					ssr = transparent_ssr_trace(vertex, normal, view, roughness, projection_matrix, inv_projection_matrix, scene_data.screen_pixel_size, scene_data.taa_frame_count) * smoothstep(0.0, 1.0, 1.0 - clamp((roughness - 0.6) / (0.7 - 0.6), 0.0, 1.0));
				}
			} else {
				bool resolve_ssr = bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_RESOLVE_SSR);

				float ssr_mip_level = 0.0;
				if (resolve_ssr) {
#ifdef USE_MULTIVIEW
					ssr_mip_level = textureLod(sampler2DArray(ssr_mip_level_buffer, SAMPLER_NEAREST_CLAMP), vec3(screen_uv, ViewIndex), 0.0).x;
#else
					ssr_mip_level = textureLod(sampler2D(ssr_mip_level_buffer, SAMPLER_NEAREST_CLAMP), screen_uv, 0.0).x;
#endif // USE_MULTIVIEW

					ssr_mip_level *= 14.0;
				}

#ifdef USE_MULTIVIEW
				ssr = textureLod(sampler2DArray(ssr_buffer, SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP), vec3(screen_uv, ViewIndex), ssr_mip_level);
#else
				ssr = textureLod(sampler2D(ssr_buffer, SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP), screen_uv, ssr_mip_level);
#endif // USE_MULTIVIEW

				if (resolve_ssr) {
					const vec3 rec709_luminance_weights = vec3(0.2126, 0.7152, 0.0722);
					ssr.rgb *= max(texelFetch(sampler2D(ss_exposure_texture, SAMPLER_NEAREST_CLAMP), ivec2(0, 0), 0).r, 1e-6) / (max(1.0 - dot(ssr.rgb, rec709_luminance_weights), 1e-4) * implementation_data.ss_exposure);
				}
			}

			ssr_confidence = ssr.a;
			// Apply fade when approaching 0.7 roughness to smoothen the harsh cutoff in the main SSR trace pass.
			if (!transparent_ssr && !bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_STOCHASTIC_SSR)) {
				ssr *= smoothstep(0.0, 1.0, 1.0 - clamp((roughness - 0.6) / (0.7 - 0.6), 0.0, 1.0));
			}

			// Alpha is premultiplied.
			indirect_specular_light = indirect_specular_light * (1.0 - ssr.a) + ssr.rgb;
			specular_source = specular_source * (1.0 - ssr.a) + vec4(0.0, 0.0, 0.0, ssr.a);
#if defined(INDIRECT_COAT_USED) && !defined(AMBIENT_LIGHT_DISABLED)
			cc_specular_light = cc_specular_light * (1.0 - ssr.a * coat_match_ssr) + ssr.rgb * coat_match_ssr;
#endif
		}
	}
#endif // AMBIENT_LIGHT_DISABLED

	// convert ao to direct light ao
	ao = mix(1.0, ao, ao_light_affect);

	//this saves some VGPRs
	vec3 f0 = F0(metallic, specular, albedo);

#ifdef LIGHT_CLEARCOAT_USED
	if (clearcoat > 0.0) {
		f0 = mix(f0, f0_Clear_Coat_To_Surface(f0), clearcoat);
	}
#endif

#ifndef AMBIENT_LIGHT_DISABLED
	{
#if defined(DIFFUSE_TOON)
		//simplify for toon, as
		indirect_specular_light *= specular * metallic * albedo * 2.0;
#ifdef MODE_REFLECTION_SOURCE
		source_specular_light *= specular * metallic * albedo * 2.0;
#endif
#else
#if defined(INDIRECT_SPECULAR_WEIGHT_USED) && defined(LIGHT_CODE_USED)
		// Energy compensation also feeds direct lighting below, so it must be computed regardless of decal coverage.
		float NdotV = clamp(dot(normal, view), 0.0001, 1.0);
		vec2 envBRDF = prefiltered_dfg(roughness, NdotV);
		energy_compensation = get_energy_compensation(f0, envBRDF.y);
		vec3 specular_weight;
		if (decal_coverage > 0.0) {
			float f90 = clamp(50.0 * f0.g, metallic, 1.0);
			vec3 base_weight = energy_compensation * ((f90 - f0) * envBRDF.x + f0 * envBRDF.y);
			specular_weight = mix(indirect_specular_weight, base_weight, decal_coverage);
		} else {
			specular_weight = indirect_specular_weight;
		}
#else
		// Base Layer
		float NdotV = clamp(dot(normal, view), 0.0001, 1.0);
		vec2 envBRDF = prefiltered_dfg(roughness, NdotV);
		// Multiscattering
		energy_compensation = get_energy_compensation(f0, envBRDF.y);

		// cheap luminance approximation
		float f90 = clamp(50.0 * f0.g, metallic, 1.0);
		vec3 specular_weight = energy_compensation * ((f90 - f0) * envBRDF.x + f0 * envBRDF.y);
#ifdef INDIRECT_SPECULAR_WEIGHT_USED
		specular_weight = mix(indirect_specular_weight, specular_weight, decal_coverage);
#endif
#endif
		indirect_specular_light *= specular_weight;
#ifdef MODE_REFLECTION_SOURCE
		source_specular_light *= specular_weight;
#endif

#if defined(INDIRECT_COAT_USED)
		indirect_specular_light += cc_specular_light * indirect_coat_weight * (1.0 - decal_coverage);
#ifdef MODE_REFLECTION_SOURCE
		source_specular_light += source_cc_specular_light * indirect_coat_weight * (1.0 - decal_coverage);
#endif
#elif defined(LIGHT_CLEARCOAT_USED)
		float geo_NdotV = max(dot(CLEARCOAT_NORMAL, view), 0.0001);
		// The clearcoat layer assumes an IOR of 1.5 (4% reflectance).
		// Attenuate underlying diffuse/specular by clearcoat fresnel (ONLY fresnel, hence we don't just invert the BRDF below).
		float NdotV5 = SchlickFresnel(geo_NdotV);
		float F = mix(0.04, 1.0, NdotV5) * clearcoat;
		float cc_attenuation = 1.0 - F;

		ambient_light *= cc_attenuation;
		indirect_specular_light *= cc_attenuation;

		// Clearcoat Layer
		// We don't need DFG for clearcoat, so we can use the fresnel directly.
		indirect_specular_light += cc_specular_light * F;
#ifdef MODE_REFLECTION_SOURCE
		source_specular_light = source_specular_light * cc_attenuation + cc_specular_light * F;
#endif
#endif

#endif // DIFFUSE_TOON
	}

#endif // !AMBIENT_LIGHT_DISABLED
#endif //GI !defined(MODE_RENDER_DEPTH) && !defined(MODE_UNSHADED)

// LIGHTING
#if !defined(MODE_RENDER_DEPTH) && !defined(MODE_UNSHADED)

#ifdef USE_VERTEX_LIGHTING
	diffuse_light += diffuse_light_interp.rgb;
	direct_specular_light += specular_light_interp.rgb * f0;
#endif

	{ // Directional light.

		// Do shadow and lighting in two passes to reduce register pressure.
#if !defined(SHADOWS_DISABLED) && !defined(DIRECTIONAL_SHADOWS_DISABLED)
		uint shadow0 = 0;
		uint shadow1 = 0;

		float shadowmask = 1.0;

#ifdef USE_LIGHTMAP
		uint shadowmask_mode = LIGHTMAP_SHADOWMASK_MODE_NONE;

		if (bool(instances.data[instance_index].flags & INSTANCE_FLAGS_USE_LIGHTMAP)) {
			const uint ofs = instances.data[instance_index].gi_offset & 0xFFFF;
			shadowmask_mode = lightmaps.data[ofs].flags;

			if (shadowmask_mode != LIGHTMAP_SHADOWMASK_MODE_NONE) {
				const uint slice = instances.data[instance_index].gi_offset >> 16;
				const vec2 scaled_uv = uv2 * instances.data[instance_index].lightmap_uv_scale.zw + instances.data[instance_index].lightmap_uv_scale.xy;
				const vec3 uvw = vec3(scaled_uv, float(slice));

				if (sc_use_lightmap_bicubic_filter()) {
					shadowmask = texture_array_bicubic(lightmap_textures[MAX_LIGHTMAP_TEXTURES + ofs], uvw, lightmaps.data[ofs].light_texture_size).x;
				} else {
					shadowmask = textureLod(sampler2DArray(lightmap_textures[MAX_LIGHTMAP_TEXTURES + ofs], SAMPLER_LINEAR_CLAMP), uvw, 0.0).x;
				}
			}
		}

		if (shadowmask_mode != LIGHTMAP_SHADOWMASK_MODE_ONLY) {
#endif // USE_LIGHTMAP

#ifdef USE_VERTEX_LIGHTING
			// Only process the first light's shadow for vertex lighting.
			for (uint i = 0; i < 1; i++) {
#else
		for (uint i = 0; i < 8; i++) {
			if (i >= scene_data.directional_light_count) {
				break;
			}
#endif

				if (!bool(directional_lights.data[i].mask & instances.data[instance_index].layer_mask)) {
					continue; //not masked
				}

				if (directional_lights.data[i].bake_mode == LIGHT_BAKE_STATIC && bool(instances.data[instance_index].flags & INSTANCE_FLAGS_USE_LIGHTMAP)) {
					continue; // Statically baked light and object uses lightmap, skip
				}

#ifdef LIGHT_ENDS_AT_HORIZON
				if (light_skips_surface(normal, hvec3(directional_lights.data[i].direction), sc_use_directional_soft_shadows() ? half(directional_lights.data[i].size) : half(0.0))) {
					continue;
				}
#endif

				float shadow = 1.0;

				if (directional_lights.data[i].shadow_opacity > 0.001) {
					float shadow_fade = smoothstep(directional_lights.data[i].fade_from, directional_lights.data[i].fade_to, bool(directional_lights.data[i].fade_by_distance) ? -length(vertex) : vertex.z);
					if (shadow_fade < 1.0) {
					float depth_z = directional_zone_depth(directional_lights.data[i].fade_by_distance, vertex);
					vec3 light_dir = directional_lights.data[i].direction;
					vec3 base_normal_bias = geo_normal * (1.0 - max(0.0, dot(light_dir, -geo_normal)));
					base_normal_bias -= light_dir * dot(light_dir, base_normal_bias);

#define BIAS_FUNC(m_var, m_idx) \
	m_var.xyz += light_dir * directional_lights.data[i].shadow_bias[m_idx] + base_normal_bias * directional_lights.data[i].shadow_normal_bias[m_idx];

					//version with soft shadows, more expensive
					if (sc_use_directional_soft_shadows() && directional_lights.data[i].softshadow_angle > 0) {
						if (bool(scene_data.flags & SCENE_DATA_FLAGS_USE_THIN_CASTER_PCSS)) {
							float penumbra_scale = directional_lights.data[i].softshadow_angle * directional_lights.data[i].soft_shadow_scale;
							vec4 split_ends = directional_lights.data[i].shadow_split_offsets;
							uint last_cascade = split_ends.w > 0.0 ? 3u : (split_ends.y > 0.0 ? 1u : 0u);
							uint cascade = min(depth_z < split_ends.x ? 0u : (depth_z < split_ends.y ? 1u : (depth_z < split_ends.z ? 2u : 3u)), last_cascade);
							float split_end = cascade == 0u ? split_ends.x : (cascade == 1u ? split_ends.y : (cascade == 2u ? split_ends.z : split_ends.w));
							float pssm_blend = directional_lights.data[i].blend_splits && cascade < last_cascade ? smoothstep(split_end * directional_lights.data[i].split_blend_start, split_end, depth_z) : 0.0;

							for (uint pass = 0u; pass < 2u && depth_z < split_end; pass++) {
								if (pass == 1u && pssm_blend <= 0.0) {
									break;
								}
								uint c = cascade + pass;
								vec4 v = vec4(vertex, 1.0);
								mat4 shadow_matrix;
								vec2 uv_per_meter;
								float z_range;
								if (c == 0u) {
									BIAS_FUNC(v, 0)
									shadow_matrix = directional_lights.data[i].shadow_matrix1;
									uv_per_meter = directional_lights.data[i].uv_scale1;
									z_range = directional_lights.data[i].shadow_z_range.x;
								} else if (c == 1u) {
									BIAS_FUNC(v, 1)
									shadow_matrix = directional_lights.data[i].shadow_matrix2;
									uv_per_meter = directional_lights.data[i].uv_scale2;
									z_range = directional_lights.data[i].shadow_z_range.y;
								} else if (c == 2u) {
									BIAS_FUNC(v, 2)
									shadow_matrix = directional_lights.data[i].shadow_matrix3;
									uv_per_meter = directional_lights.data[i].uv_scale3;
									z_range = directional_lights.data[i].shadow_z_range.z;
								} else {
									BIAS_FUNC(v, 3)
									shadow_matrix = directional_lights.data[i].shadow_matrix4;
									uv_per_meter = directional_lights.data[i].uv_scale4;
									z_range = directional_lights.data[i].shadow_z_range.w;
								}
								vec4 pssm_coord = shadow_matrix * v;
								pssm_coord /= pssm_coord.w;
								vec2 depth_gradient = directional_shadow_depth_gradient(shadow_matrix, geo_normal, light_dir);
								float s = sample_directional_thin_caster_shadow(directional_shadow_atlas, pssm_coord.xyz, depth_gradient, uv_per_meter, z_range, penumbra_scale, scene_data.directional_shadow_pixel_size, scene_data.taa_frame_count);
								shadow = pass == 0u ? s : mix(shadow, s, pssm_blend);
							}
						} else {
							uint blend_count = 0;
							const uint blend_max = directional_lights.data[i].blend_splits ? 2 : 1;

							if (depth_z < directional_lights.data[i].shadow_split_offsets.x) {
								vec4 v = vec4(vertex, 1.0);

								BIAS_FUNC(v, 0)

								vec4 pssm_coord = (directional_lights.data[i].shadow_matrix1 * v);
								pssm_coord /= pssm_coord.w;

								float range_pos = dot(directional_lights.data[i].direction, v.xyz);
								float range_begin = directional_lights.data[i].shadow_range_begin.x;
								float test_radius = (range_pos - range_begin) * directional_lights.data[i].softshadow_angle;
								vec2 tex_scale = directional_lights.data[i].uv_scale1 * test_radius;
								shadow = sample_directional_soft_shadow(directional_shadow_atlas, pssm_coord.xyz, tex_scale * directional_lights.data[i].soft_shadow_scale, scene_data.taa_frame_count);
								blend_count++;
							}

							if (blend_count < blend_max && depth_z < directional_lights.data[i].shadow_split_offsets.y) {
								vec4 v = vec4(vertex, 1.0);

								BIAS_FUNC(v, 1)

								vec4 pssm_coord = (directional_lights.data[i].shadow_matrix2 * v);
								pssm_coord /= pssm_coord.w;

								float range_pos = dot(directional_lights.data[i].direction, v.xyz);
								float range_begin = directional_lights.data[i].shadow_range_begin.y;
								float test_radius = (range_pos - range_begin) * directional_lights.data[i].softshadow_angle;
								vec2 tex_scale = directional_lights.data[i].uv_scale2 * test_radius;
								float s = sample_directional_soft_shadow(directional_shadow_atlas, pssm_coord.xyz, tex_scale * directional_lights.data[i].soft_shadow_scale, scene_data.taa_frame_count);

								if (blend_count == 0) {
									shadow = s;
								} else {
									float blend = smoothstep(0.0, directional_lights.data[i].shadow_split_offsets.x, depth_z);
									shadow = mix(shadow, s, blend);
								}

								blend_count++;
							}

							if (blend_count < blend_max && depth_z < directional_lights.data[i].shadow_split_offsets.z) {
								vec4 v = vec4(vertex, 1.0);

								BIAS_FUNC(v, 2)

								vec4 pssm_coord = (directional_lights.data[i].shadow_matrix3 * v);
								pssm_coord /= pssm_coord.w;

								float range_pos = dot(directional_lights.data[i].direction, v.xyz);
								float range_begin = directional_lights.data[i].shadow_range_begin.z;
								float test_radius = (range_pos - range_begin) * directional_lights.data[i].softshadow_angle;
								vec2 tex_scale = directional_lights.data[i].uv_scale3 * test_radius;
								float s = sample_directional_soft_shadow(directional_shadow_atlas, pssm_coord.xyz, tex_scale * directional_lights.data[i].soft_shadow_scale, scene_data.taa_frame_count);

								if (blend_count == 0) {
									shadow = s;
								} else {
									float blend = smoothstep(directional_lights.data[i].shadow_split_offsets.x, directional_lights.data[i].shadow_split_offsets.y, depth_z);
									shadow = mix(shadow, s, blend);
								}

								blend_count++;
							}

							if (blend_count < blend_max && depth_z < directional_lights.data[i].shadow_split_offsets.w) {
								vec4 v = vec4(vertex, 1.0);

								BIAS_FUNC(v, 3)

								vec4 pssm_coord = (directional_lights.data[i].shadow_matrix4 * v);
								pssm_coord /= pssm_coord.w;

								float range_pos = dot(directional_lights.data[i].direction, v.xyz);
								float range_begin = directional_lights.data[i].shadow_range_begin.w;
								float test_radius = (range_pos - range_begin) * directional_lights.data[i].softshadow_angle;
								vec2 tex_scale = directional_lights.data[i].uv_scale4 * test_radius;
								float s = sample_directional_soft_shadow(directional_shadow_atlas, pssm_coord.xyz, tex_scale * directional_lights.data[i].soft_shadow_scale, scene_data.taa_frame_count);

								if (blend_count == 0) {
									shadow = s;
								} else {
									float blend = smoothstep(directional_lights.data[i].shadow_split_offsets.y, directional_lights.data[i].shadow_split_offsets.z, depth_z);
									shadow = mix(shadow, s, blend);
								}
							}
						}

					} else { //no soft shadows

						vec2 pcf_atlas_size = vec2(1.0);
						if (scene_data.directional_light_count > 1u) {
							uint shadow_dir_count = 0u;
							for (uint j = 0u; j < 8u && j < scene_data.directional_light_count; j++) {
								if (directional_lights.data[j].shadow_opacity > 0.001) {
									shadow_dir_count++;
								}
							}
							pcf_atlas_size = vec2(shadow_dir_count <= 1u ? 1.0 : (shadow_dir_count <= 4u ? 0.5 : 0.25), shadow_dir_count <= 2u ? 1.0 : 0.5);
						}
						vec4 split_ends = directional_lights.data[i].shadow_split_offsets;

						vec4 pssm_coord;
						float blur_factor = 1.0;
						uint cascade = 0u;

						if (depth_z < split_ends.x) {
							vec4 v = vec4(vertex, 1.0);
							BIAS_FUNC(v, 0)
							pssm_coord = (directional_lights.data[i].shadow_matrix1 * v);
						} else if (depth_z < split_ends.y) {
							vec4 v = vec4(vertex, 1.0);
							BIAS_FUNC(v, 1)
							pssm_coord = (directional_lights.data[i].shadow_matrix2 * v);
							if (!directional_lights.data[i].blend_splits) {
								blur_factor = split_ends.x / split_ends.y;
							}
							cascade = 1u;
						} else if (depth_z < split_ends.z) {
							vec4 v = vec4(vertex, 1.0);
							BIAS_FUNC(v, 2)
							pssm_coord = (directional_lights.data[i].shadow_matrix3 * v);
							if (!directional_lights.data[i].blend_splits) {
								blur_factor = split_ends.x / split_ends.z;
							}
							cascade = 2u;
						} else {
							vec4 v = vec4(vertex, 1.0);
							BIAS_FUNC(v, 3)
							pssm_coord = (directional_lights.data[i].shadow_matrix4 * v);
							if (!directional_lights.data[i].blend_splits) {
								blur_factor = split_ends.x / split_ends.w;
							}
							cascade = 3u;
						}

						pssm_coord /= pssm_coord.w;

						vec4 uv_bounds = directional_shadow_pcf_bounds(pssm_coord.xy, split_ends, cascade, pcf_atlas_size, scene_data.directional_shadow_pixel_size);
						shadow = sample_directional_pcf_shadow(directional_shadow_atlas, scene_data.directional_shadow_pixel_size * directional_lights.data[i].soft_shadow_scale * blur_factor, pssm_coord, uv_bounds, scene_data.taa_frame_count);

						if (directional_lights.data[i].blend_splits) {
							float pssm_blend = 0.0;
							if (depth_z < split_ends.x) {
								pssm_blend = smoothstep(split_ends.x * directional_lights.data[i].split_blend_start, split_ends.x, depth_z);
							} else if (depth_z < split_ends.y) {
								if (split_ends.z > 0.0 || !bool(implementation_data.shading_flags & SHADING_FLAGS_BLEND_ONLY_EXISTING_SPLITS)) {
									pssm_blend = smoothstep(split_ends.y * directional_lights.data[i].split_blend_start, split_ends.y, depth_z);
								}
							} else if (depth_z < split_ends.z) {
								pssm_blend = smoothstep(split_ends.z * directional_lights.data[i].split_blend_start, split_ends.z, depth_z);
							}

							if (pssm_blend > 0.0) {
								uint cascade2;
								vec4 v = vec4(vertex, 1.0);
								if (depth_z < split_ends.x) {
									BIAS_FUNC(v, 1)
									pssm_coord = (directional_lights.data[i].shadow_matrix2 * v);
									cascade2 = 1u;
								} else if (depth_z < split_ends.y) {
									BIAS_FUNC(v, 2)
									pssm_coord = (directional_lights.data[i].shadow_matrix3 * v);
									cascade2 = 2u;
								} else {
									BIAS_FUNC(v, 3)
									pssm_coord = (directional_lights.data[i].shadow_matrix4 * v);
									cascade2 = 3u;
								}

								pssm_coord /= pssm_coord.w;

								vec4 uv_bounds2 = directional_shadow_pcf_bounds(pssm_coord.xy, split_ends, cascade2, pcf_atlas_size, scene_data.directional_shadow_pixel_size);
								float shadow2 = sample_directional_pcf_shadow(directional_shadow_atlas, scene_data.directional_shadow_pixel_size * directional_lights.data[i].soft_shadow_scale, pssm_coord, uv_bounds2, scene_data.taa_frame_count);
								shadow = mix(shadow, shadow2, pssm_blend);
							}
						}
					}
					}

#ifdef USE_LIGHTMAP
					if (shadowmask_mode == LIGHTMAP_SHADOWMASK_MODE_REPLACE) {
						shadow = far_shadow_mix(i, shadow, shadowmask, shadow_fade, vertex, geo_normal);
					} else if (shadowmask_mode == LIGHTMAP_SHADOWMASK_MODE_OVERLAY) {
						shadow = shadowmask * far_shadow_mix(i, shadow, 1.0, shadow_fade, vertex, geo_normal);
					} else {
#endif
						shadow = far_shadow_mix(i, shadow, 1.0, shadow_fade, vertex, geo_normal);
#ifdef USE_LIGHTMAP
					}
#endif

#ifdef USE_VERTEX_LIGHTING
					diffuse_light *= mix(1.0, shadow, diffuse_light_interp.a);
					direct_specular_light *= mix(1.0, shadow, specular_light_interp.a);
#endif

#undef BIAS_FUNC

					//process sscs
					if (shadow > 0.0 && bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_USE_SSCS) && directional_lights.data[i].sscs_index != 0xFFFFFFFF) {
#ifdef USE_MULTIVIEW
						float sscs_layer = float(directional_lights.data[i].sscs_index * 2u + uint(ViewIndex));
#else
					float sscs_layer = float(directional_lights.data[i].sscs_index);
#endif // USE_MULTIVIEW
						float sscs_shadow = textureLod(sampler2DArray(sscs_buffer, SAMPLER_LINEAR_CLAMP), vec3(screen_uv, sscs_layer), 0.0).r;

						shadow = min(shadow, sscs_shadow);
					}
				} // shadows

				if (i < 4) {
					shadow0 |= uint(clamp(shadow * 255.0, 0.0, 255.0)) << (i * 8);
				} else {
					shadow1 |= uint(clamp(shadow * 255.0, 0.0, 255.0)) << ((i - 4) * 8);
				}
			}

#ifdef USE_LIGHTMAP
		} else { // shadowmask_mode == LIGHTMAP_SHADOWMASK_MODE_ONLY

#ifdef USE_VERTEX_LIGHTING
			diffuse_light *= mix(1.0, shadowmask, diffuse_light_interp.a);
			direct_specular_light *= mix(1.0, shadowmask, specular_light_interp.a);
#endif

			shadow0 |= uint(clamp(shadowmask * 255.0, 0.0, 255.0));
		}
#endif // USE_LIGHTMAP

#endif // SHADOWS_DISABLED

#ifndef USE_VERTEX_LIGHTING

		for (uint i = 0; i < 8; i++) {
			if (i >= scene_data.directional_light_count) {
				break;
			}

			if (!bool(directional_lights.data[i].mask & instances.data[instance_index].layer_mask)) {
				continue; //not masked
			}

			if (directional_lights.data[i].bake_mode == LIGHT_BAKE_STATIC && bool(instances.data[instance_index].flags & INSTANCE_FLAGS_USE_LIGHTMAP)) {
				continue; // Statically baked light and object uses lightmap, skip
			}

#ifdef LIGHT_ENDS_AT_HORIZON
			if (light_skips_surface(normal, hvec3(directional_lights.data[i].direction), sc_use_directional_soft_shadows() ? half(directional_lights.data[i].size) : half(0.0))) {
				continue;
			}
#endif

#ifdef LIGHT_TRANSMITTANCE_USED
			float transmittance_z = transmittance_depth;
#if !defined(SHADOWS_DISABLED) && !defined(DIRECTIONAL_SHADOWS_DISABLED)
			if (directional_lights.data[i].shadow_opacity > 0.001) {
				float depth_z = directional_zone_depth(directional_lights.data[i].fade_by_distance, vertex);

				if (depth_z < directional_lights.data[i].shadow_split_offsets.x) {
					vec4 trans_vertex = vec4(vertex - geo_normal * directional_lights.data[i].shadow_transmittance_bias.x, 1.0);
					vec4 trans_coord = directional_lights.data[i].shadow_matrix1 * trans_vertex;
					trans_coord /= trans_coord.w;

					float shadow_z = textureLod(sampler2D(directional_shadow_atlas, SAMPLER_LINEAR_CLAMP), trans_coord.xy, 0.0).r;
					shadow_z *= directional_lights.data[i].shadow_z_range.x;
					float z = trans_coord.z * directional_lights.data[i].shadow_z_range.x;

					transmittance_z = z - shadow_z;
				} else if (depth_z < directional_lights.data[i].shadow_split_offsets.y) {
					vec4 trans_vertex = vec4(vertex - geo_normal * directional_lights.data[i].shadow_transmittance_bias.y, 1.0);
					vec4 trans_coord = directional_lights.data[i].shadow_matrix2 * trans_vertex;
					trans_coord /= trans_coord.w;

					float shadow_z = textureLod(sampler2D(directional_shadow_atlas, SAMPLER_LINEAR_CLAMP), trans_coord.xy, 0.0).r;
					shadow_z *= directional_lights.data[i].shadow_z_range.y;
					float z = trans_coord.z * directional_lights.data[i].shadow_z_range.y;

					transmittance_z = z - shadow_z;
				} else if (depth_z < directional_lights.data[i].shadow_split_offsets.z) {
					vec4 trans_vertex = vec4(vertex - geo_normal * directional_lights.data[i].shadow_transmittance_bias.z, 1.0);
					vec4 trans_coord = directional_lights.data[i].shadow_matrix3 * trans_vertex;
					trans_coord /= trans_coord.w;

					float shadow_z = textureLod(sampler2D(directional_shadow_atlas, SAMPLER_LINEAR_CLAMP), trans_coord.xy, 0.0).r;
					shadow_z *= directional_lights.data[i].shadow_z_range.z;
					float z = trans_coord.z * directional_lights.data[i].shadow_z_range.z;

					transmittance_z = z - shadow_z;
				} else {
					vec4 trans_vertex = vec4(vertex - geo_normal * directional_lights.data[i].shadow_transmittance_bias.w, 1.0);
					vec4 trans_coord = directional_lights.data[i].shadow_matrix4 * trans_vertex;
					trans_coord /= trans_coord.w;

					float shadow_z = textureLod(sampler2D(directional_shadow_atlas, SAMPLER_LINEAR_CLAMP), trans_coord.xy, 0.0).r;
					shadow_z *= directional_lights.data[i].shadow_z_range.w;
					float z = trans_coord.z * directional_lights.data[i].shadow_z_range.w;

					transmittance_z = z - shadow_z;
				}
			}
#endif // !SHADOWS_DISABLED
#endif // LIGHT_TRANSMITTANCE_USED

			float shadow = 1.0;
#if !defined(SHADOWS_DISABLED) && !defined(DIRECTIONAL_SHADOWS_DISABLED)
			if (i < 4) {
				shadow = float(shadow0 >> (i * 8u) & 0xFFu) * (1.0 / 255.0);
			} else {
				shadow = float(shadow1 >> ((i - 4u) * 8u) & 0xFFu) * (1.0 / 255.0);
			}

			shadow = mix(1.0, shadow, directional_lights.data[i].shadow_opacity);
#endif
			if (shadow > 0.0 && directional_lights.data[i].cloud_shadow_strength > 0.0) {
				shadow *= directional_cloud_shadow(i, vertex);
			}

			blur_shadow(shadow);

#ifdef LIGHT_ENDS_AT_HORIZON
			if (shadow <= 0.0 && bool(implementation_data.shading_flags & SHADING_FLAGS_SKIP_UNLIT_SURFACES)) {
				continue;
			}
#endif

#ifdef DEBUG_DRAW_PSSM_SPLITS
			vec3 tint = vec3(1.0);
			float tint_depth = directional_zone_depth(directional_lights.data[i].fade_by_distance, vertex);
			if (tint_depth < directional_lights.data[i].shadow_split_offsets.x) {
				tint = vec3(1.0, 0.0, 0.0);
			} else if (tint_depth < directional_lights.data[i].shadow_split_offsets.y) {
				tint = vec3(0.0, 1.0, 0.0);
			} else if (tint_depth < directional_lights.data[i].shadow_split_offsets.z) {
				tint = vec3(0.0, 0.0, 1.0);
			} else {
				tint = vec3(1.0, 1.0, 0.0);
			}
			tint = mix(tint, vec3(1.0), shadow);
			shadow = 1.0;
#endif

			float size_A = sc_use_directional_soft_shadows() ? directional_lights.data[i].size : 0.0;

			light_compute(normal, directional_lights.data[i].direction, view, size_A,
#ifndef DEBUG_DRAW_PSSM_SPLITS
					directional_lights.data[i].color * directional_lights.data[i].energy,
#else
					directional_lights.data[i].color * directional_lights.data[i].energy * tint,
#endif
					true, shadow, f0, roughness, metallic, directional_lights.data[i].specular, albedo, alpha, screen_uv, energy_compensation,
#ifdef LIGHT_BACKLIGHT_USED
					backlight,
#endif
#ifdef LIGHT_TRANSMITTANCE_USED
					transmittance_color,
					transmittance_depth,
					transmittance_boost,
					transmittance_z,
#endif
#ifdef LIGHT_RIM_USED
					rim, rim_tint,
#endif
#ifdef LIGHT_CLEARCOAT_USED
					clearcoat, clearcoat_roughness, CLEARCOAT_NORMAL,
#endif // LIGHT_CLEARCOAT_USED
#ifdef LIGHT_ANISOTROPY_USED
					binormal,
					tangent, anisotropy,
#endif
					diffuse_light,
					direct_specular_light);
		}
#endif // USE_VERTEX_LIGHTING
	}

#ifndef USE_VERTEX_LIGHTING
#ifdef LIGHT_BACKLIGHT_USED
#define DIRECT_ARGS_BACKLIGHT backlight,
#else
#define DIRECT_ARGS_BACKLIGHT
#endif
#ifdef LIGHT_TRANSMITTANCE_USED
#define DIRECT_ARGS_TRANSMITTANCE transmittance_color, transmittance_depth, transmittance_boost,
#else
#define DIRECT_ARGS_TRANSMITTANCE
#endif
#ifdef LIGHT_RIM_USED
#define DIRECT_ARGS_RIM rim, rim_tint,
#else
#define DIRECT_ARGS_RIM
#endif
#ifdef LIGHT_CLEARCOAT_USED
#define DIRECT_ARGS_CLEARCOAT clearcoat, clearcoat_roughness, CLEARCOAT_NORMAL,
#else
#define DIRECT_ARGS_CLEARCOAT
#endif
#ifdef LIGHT_ANISOTROPY_USED
#define DIRECT_ARGS_ANISOTROPY binormal, tangent, anisotropy,
#else
#define DIRECT_ARGS_ANISOTROPY
#endif
#define DIRECT_LAMP_ARGS light_index, vertex, view, normal, vertex_ddx, vertex_ddy, f0, roughness, metallic, scene_data.taa_frame_count, albedo, alpha, screen_uv, energy_compensation, DIRECT_ARGS_BACKLIGHT DIRECT_ARGS_TRANSMITTANCE DIRECT_ARGS_RIM DIRECT_ARGS_CLEARCOAT DIRECT_ARGS_ANISOTROPY
#ifdef DIRECT_RESAMPLED_ROUTE
	if (sc_use_direct_resampled()) {
		direct_record_begin(scene_data, vertex);
	}
#endif
	if (!sc_out_of_lamp_reach() && bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_HAS_OMNI_LIGHTS)) {

		uint cluster_omni_offset = cluster_offset;

		uint item_min;
		uint item_max;
		uint item_from;
		uint item_to;

		cluster_get_item_range(cluster_omni_offset + implementation_data.max_cluster_element_count_div_32 + cluster_z, item_min, item_max, item_from, item_to);

		item_from = subgroupBroadcastFirst(subgroupMin(item_from));
		item_to = subgroupBroadcastFirst(subgroupMax(item_to));

		for (uint i = item_from; i < item_to; i++) {
			uint mask = cluster_buffer.data[cluster_omni_offset + i];
			mask &= cluster_get_range_clip_mask(i, item_min, item_max);

			uint merged_mask = subgroupBroadcastFirst(subgroupOr(mask));
			while (merged_mask != 0) {
				uint bit = findMSB(merged_mask);
				merged_mask &= ~(1u << bit);

				if (((1u << bit) & mask) == 0) { //do not process if not originally here
					continue;
				}

				uint light_index = 32 * i + bit;

				if (!bool(omni_lights.data[light_index].mask & instances.data[instance_index].layer_mask)) {
					continue; //not masked
				}

				if (omni_lights.data[light_index].bake_mode == LIGHT_BAKE_STATIC && bool(instances.data[instance_index].flags & INSTANCE_FLAGS_USE_LIGHTMAP)) {
					continue; // Statically baked light and object uses lightmap, skip
				}

#ifdef DIRECT_RESAMPLED_ROUTE
				int direct_passes = -1;
				if (sc_use_direct_resampled()) {
					direct_passes = direct_route(omni_lights.data[light_index].flags, omni_lights.data[light_index].position, omni_lights.data[light_index].inv_radius);
					if (direct_passes == 0) {
						continue;
					}
#ifdef DIRECT_TAIL_FOLD
					if (direct_passes > 0) {
						direct_tail_fold(omni_lights.data[light_index].flags, omni_lights.data[light_index].color);
						if (direct_tail_color == vec3(0.0)) {
							continue;
						}
					}
#endif
				}
#ifndef DIRECT_TAIL_FOLD
				for (int direct_pass = 0; direct_pass < max(direct_passes, 1); direct_pass++) {
					float direct_scale = direct_passes > 0 ? direct_tail_pass(omni_lights.data[light_index].flags, omni_lights.data[light_index].color, direct_pass) : 1.0;
					hvec3 lamp_diffuse = direct_passes > 0 ? hvec3(0.0) : diffuse_light;
					hvec3 lamp_specular = direct_passes > 0 ? hvec3(0.0) : direct_specular_light;
					light_process_omni(DIRECT_LAMP_ARGS lamp_diffuse, lamp_specular);
					if (direct_passes > 0) {
						diffuse_light += hvec3(vec3(lamp_diffuse) * direct_scale);
						direct_specular_light += hvec3(vec3(lamp_specular) * direct_scale);
					} else {
						diffuse_light = lamp_diffuse;
						direct_specular_light = lamp_specular;
					}
				}
				continue;
#endif
#endif
				light_process_omni(DIRECT_LAMP_ARGS diffuse_light, direct_specular_light);
			}
		}
	}

	if (!sc_out_of_lamp_reach() && bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_HAS_SPOT_LIGHTS)) {

		uint cluster_spot_offset = cluster_offset + implementation_data.cluster_type_size;

		uint item_min;
		uint item_max;
		uint item_from;
		uint item_to;

		cluster_get_item_range(cluster_spot_offset + implementation_data.max_cluster_element_count_div_32 + cluster_z, item_min, item_max, item_from, item_to);

		item_from = subgroupBroadcastFirst(subgroupMin(item_from));
		item_to = subgroupBroadcastFirst(subgroupMax(item_to));

		for (uint i = item_from; i < item_to; i++) {
			uint mask = cluster_buffer.data[cluster_spot_offset + i];
			mask &= cluster_get_range_clip_mask(i, item_min, item_max);

			uint merged_mask = subgroupBroadcastFirst(subgroupOr(mask));
			while (merged_mask != 0) {
				uint bit = findMSB(merged_mask);
				merged_mask &= ~(1u << bit);

				if (((1u << bit) & mask) == 0) { //do not process if not originally here
					continue;
				}

				uint light_index = 32 * i + bit;

				if (!bool(spot_lights.data[light_index].mask & instances.data[instance_index].layer_mask)) {
					continue; //not masked
				}

				if (spot_lights.data[light_index].bake_mode == LIGHT_BAKE_STATIC && bool(instances.data[instance_index].flags & INSTANCE_FLAGS_USE_LIGHTMAP)) {
					continue; // Statically baked light and object uses lightmap, skip
				}

#ifdef DIRECT_RESAMPLED_ROUTE
				int direct_passes = -1;
				if (sc_use_direct_resampled()) {
					direct_passes = direct_route(spot_lights.data[light_index].flags, spot_lights.data[light_index].position, spot_lights.data[light_index].inv_radius);
					if (direct_passes == 0) {
						continue;
					}
#ifdef DIRECT_TAIL_FOLD
					if (direct_passes > 0) {
						direct_tail_fold(spot_lights.data[light_index].flags, spot_lights.data[light_index].color);
						if (direct_tail_color == vec3(0.0)) {
							continue;
						}
					}
#endif
				}
#ifndef DIRECT_TAIL_FOLD
				for (int direct_pass = 0; direct_pass < max(direct_passes, 1); direct_pass++) {
					float direct_scale = direct_passes > 0 ? direct_tail_pass(spot_lights.data[light_index].flags, spot_lights.data[light_index].color, direct_pass) : 1.0;
					hvec3 lamp_diffuse = direct_passes > 0 ? hvec3(0.0) : diffuse_light;
					hvec3 lamp_specular = direct_passes > 0 ? hvec3(0.0) : direct_specular_light;
					light_process_spot(DIRECT_LAMP_ARGS lamp_diffuse, lamp_specular);
					if (direct_passes > 0) {
						diffuse_light += hvec3(vec3(lamp_diffuse) * direct_scale);
						direct_specular_light += hvec3(vec3(lamp_specular) * direct_scale);
					} else {
						diffuse_light = lamp_diffuse;
						direct_specular_light = lamp_specular;
					}
				}
				continue;
#endif
#endif
				light_process_spot(DIRECT_LAMP_ARGS diffuse_light, direct_specular_light);
			}
		}
	}
#undef DIRECT_LAMP_ARGS
#undef DIRECT_ARGS_BACKLIGHT
#undef DIRECT_ARGS_TRANSMITTANCE
#undef DIRECT_ARGS_RIM
#undef DIRECT_ARGS_CLEARCOAT
#undef DIRECT_ARGS_ANISOTROPY

	if (!sc_out_of_lamp_reach() && sc_cluster_has_area_light()) {

		uint cluster_area_offset = cluster_offset + implementation_data.cluster_type_size * 2;

		uint item_min;
		uint item_max;
		uint item_from;
		uint item_to;

		cluster_get_item_range(cluster_area_offset + implementation_data.max_cluster_element_count_div_32 + cluster_z, item_min, item_max, item_from, item_to);

		item_from = subgroupBroadcastFirst(subgroupMin(item_from));
		item_to = subgroupBroadcastFirst(subgroupMax(item_to));

		for (uint i = item_from; i < item_to; i++) {
			uint mask = cluster_buffer.data[cluster_area_offset + i];
			mask &= cluster_get_range_clip_mask(i, item_min, item_max);

			uint merged_mask = subgroupBroadcastFirst(subgroupOr(mask));
			while (merged_mask != 0) {
				uint bit = findMSB(merged_mask);
				merged_mask &= ~(1u << bit);

				if (((1u << bit) & mask) == 0) { //do not process if not originally here
					continue;
				}

				uint light_index = 32 * i + bit;

				if (!bool(area_lights.data[light_index].mask & instances.data[instance_index].layer_mask)) {
					continue; //not masked
				}

				if (area_lights.data[light_index].bake_mode == LIGHT_BAKE_STATIC && bool(instances.data[instance_index].flags & INSTANCE_FLAGS_USE_LIGHTMAP)) {
					continue; // Statically baked light and object uses lightmap, skip
				}

				light_process_area(light_index, vertex, view, normal, vertex_ddx, vertex_ddy, f0, roughness, metallic, scene_data.taa_frame_count, albedo, alpha, screen_uv, energy_compensation,
#ifdef LIGHT_BACKLIGHT_USED
						backlight,
#endif
#ifdef LIGHT_TRANSMITTANCE_USED
						transmittance_color,
						transmittance_depth,
						transmittance_boost,
#endif
#ifdef LIGHT_RIM_USED
						rim,
						rim_tint,
#endif
#ifdef LIGHT_CLEARCOAT_USED
						clearcoat, clearcoat_roughness, CLEARCOAT_NORMAL,
#endif
#ifdef LIGHT_ANISOTROPY_USED
						binormal, tangent, anisotropy,
#endif
						diffuse_light, direct_specular_light);
			}
		}
	}
#ifdef DIRECT_RESAMPLED_ROUTE
	if (sc_use_direct_resampled() && sc_use_direct_emitters() && direct_record_ok && direct_record_tails > 0) {
		ivec2 emitter_pixel = ivec2(gl_FragCoord.xy);
		uvec2 emitter_record = texelFetch(usampler2DArray(direct_resampled, SAMPLER_NEAREST_CLAMP), ivec3(emitter_pixel, direct_record_tails), 0).xy;
		float emitter_weight = abs(uintBitsToFloat(emitter_record.y));
		if (emitter_record.x == 0xFFFFFFFFu && emitter_weight > 0.0) {
			int emitter_layer = direct_record_heads + direct_record_tails + 3;
			float emitter_visible = texelFetch(sampler2DArray(direct_shadow_factors, SAMPLER_NEAREST_CLAMP), ivec3(emitter_pixel, emitter_layer), 0).r;
			float emitter_scale = emitter_visible * emitter_weight / float(direct_record_tails);
			if (emitter_scale > 0.0) {
				ivec3 emitter_size = textureSize(usampler2DArray(direct_resampled, SAMPLER_NEAREST_CLAMP), 0);
				uint emitter_index = uint(emitter_pixel.y) * uint(emitter_size.x) + uint(emitter_pixel.x);
				vec4 emitter_geometry = direct_emitter_samples.data[emitter_index * 2u];
				vec4 emitter_color = direct_emitter_samples.data[emitter_index * 2u + 1u];
				if (emitter_geometry.w > 0.0) {
					hvec3 emitter_diffuse = hvec3(0.0);
					hvec3 emitter_specular = hvec3(0.0);
					light_process_emitter(emitter_geometry.xyz, hvec3(emitter_color.rgb), half(emitter_geometry.w), vertex, view, normal, f0, roughness, metallic, albedo, alpha, screen_uv, energy_compensation,
#ifdef LIGHT_BACKLIGHT_USED
							backlight,
#endif
#ifdef LIGHT_TRANSMITTANCE_USED
							transmittance_color, transmittance_depth, transmittance_boost,
#endif
#ifdef LIGHT_RIM_USED
							rim, rim_tint,
#endif
#ifdef LIGHT_CLEARCOAT_USED
							clearcoat, clearcoat_roughness, CLEARCOAT_NORMAL,
#endif
#ifdef LIGHT_ANISOTROPY_USED
							binormal, tangent, anisotropy,
#endif
							emitter_diffuse, emitter_specular);
					diffuse_light += emitter_diffuse * hvec3(emitter_scale);
					direct_specular_light += emitter_specular * hvec3(emitter_scale);
				}
			}
		}
	}
#endif
#endif // !USE_VERTEX_LIGHTING
#endif //!defined(MODE_RENDER_DEPTH) && !defined(MODE_UNSHADED)

#ifdef USE_SHADOW_TO_OPACITY
#ifndef MODE_RENDER_DEPTH
	alpha = min(alpha, clamp(length(ambient_light), 0.0, 1.0));

#if defined(ALPHA_SCISSOR_USED)
#ifdef MODE_RENDER_MATERIAL
	if (alpha < alpha_scissor_threshold) {
		alpha = 0.0;
	} else {
		alpha = 1.0;
	}
#else
	if (alpha < alpha_scissor_threshold) {
		discard;
	}
#endif // MODE_RENDER_MATERIAL
#endif // ALPHA_SCISSOR_USED

#endif // !MODE_RENDER_DEPTH
#endif // USE_SHADOW_TO_OPACITY

#ifdef MODE_RENDER_DEPTH

#ifdef MODE_RENDER_SDF

	{
		vec3 local_pos = (implementation_data.sdf_to_bounds * vec4(vertex, 1.0)).xyz;
		ivec3 grid_pos = implementation_data.sdf_offset + ivec3(local_pos * vec3(implementation_data.sdf_size));

		uint albedo16 = 0x1; //solid flag
		albedo16 |= clamp(uint(albedo.r * 31.0), 0, 31) << 11;
		albedo16 |= clamp(uint(albedo.g * 31.0), 0, 31) << 6;
		albedo16 |= clamp(uint(albedo.b * 31.0), 0, 31) << 1;

		imageStore(albedo_volume_grid, grid_pos, uvec4(albedo16));

		uint facing_bits = 0;
		const vec3 aniso_dir[6] = vec3[](
				vec3(1, 0, 0),
				vec3(0, 1, 0),
				vec3(0, 0, 1),
				vec3(-1, 0, 0),
				vec3(0, -1, 0),
				vec3(0, 0, -1));

		vec3 cam_normal = mat3(inv_view_matrix) * normalize(normal_interp);

		float closest_dist = -1e20;

		for (uint i = 0; i < 6; i++) {
			float d = dot(cam_normal, aniso_dir[i]);
			if (d > closest_dist) {
				closest_dist = d;
				facing_bits = (1 << i);
			}
		}

#ifdef NO_IMAGE_ATOMICS
		imageStore(geom_facing_grid, grid_pos, uvec4(imageLoad(geom_facing_grid, grid_pos).r | facing_bits)); //store facing bits
#else
		imageAtomicOr(geom_facing_grid, grid_pos, facing_bits); //store facing bits
#endif

		if (length(emission) > 0.001) {
			float lumas[6];
			vec3 light_total = vec3(0);

			for (int i = 0; i < 6; i++) {
				float strength = max(0.0, dot(cam_normal, aniso_dir[i]));
				vec3 light = emission * strength;
				light_total += light;
				lumas[i] = max(light.r, max(light.g, light.b));
			}

			float luma_total = max(light_total.r, max(light_total.g, light_total.b));

			uint light_aniso = 0;

			for (int i = 0; i < 6; i++) {
				light_aniso |= min(31, uint((lumas[i] / luma_total) * 31.0)) << (i * 5);
			}

			//compress to RGBE9995 to save space

			const float pow2to9 = 512.0f;
			const float B = 15.0f;
			const float N = 9.0f;

			float cRed = clamp(light_total.r, 0.0, 65408.0);
			float cGreen = clamp(light_total.g, 0.0, 65408.0);
			float cBlue = clamp(light_total.b, 0.0, 65408.0);

			float cMax = max(cRed, max(cGreen, cBlue));

			float expp = max(-B - 1.0f, floor(log2(cMax))) + 1.0f + B;

			float sMax = floor((cMax * exp2(B + N - expp)) + 0.5f);

			float exps = expp + 1.0f;

			if (0.0 <= sMax && sMax < pow2to9) {
				exps = expp;
			}

			float inv_scale = exp2(B + N - exps);
			float sRed = floor(cRed * inv_scale + 0.5f);
			float sGreen = floor(cGreen * inv_scale + 0.5f);
			float sBlue = floor(cBlue * inv_scale + 0.5f);
			//store as 8985 to have 2 extra neighbor bits
			uint light_rgbe = ((uint(sRed) & 0x1FFu) >> 1) | ((uint(sGreen) & 0x1FFu) << 8) | (((uint(sBlue) & 0x1FFu) >> 1) << 17) | ((uint(exps) & 0x1Fu) << 25);

			imageStore(emission_grid, grid_pos, uvec4(light_rgbe));
			imageStore(emission_aniso_grid, grid_pos, uvec4(light_aniso));
		}
	}

#endif

#ifdef MODE_RENDER_MATERIAL

	albedo_output_buffer.rgb = albedo;
	albedo_output_buffer.a = alpha;

	normal_output_buffer.rgb = encode24(normal) * 0.5 + 0.5;
	normal_output_buffer.a = 0.0;
	depth_output_buffer.r = -vertex.z;

	orm_output_buffer.r = ao;
	orm_output_buffer.g = roughness;
	orm_output_buffer.b = metallic;
	orm_output_buffer.a = sss_strength;

	emission_output_buffer.rgb = emission;
	emission_output_buffer.a = 0.0;
#endif

#ifdef MODE_RENDER_NORMAL_ROUGHNESS
	normal_roughness_output_buffer = vec4(encode24(normal) * 0.5 + 0.5, roughness);

	// We encode the dynamic static into roughness.
	// Values over 0.5 are dynamic, under 0.5 are static.
	normal_roughness_output_buffer.w = normal_roughness_output_buffer.w * (127.0 / 255.0);
	if (bool(instances.data[instance_index].flags & INSTANCE_FLAGS_DYNAMIC)) {
		normal_roughness_output_buffer.w = 1.0 - normal_roughness_output_buffer.w;
	}
	normal_roughness_output_buffer.w = normal_roughness_output_buffer.w;

#ifdef MODE_RENDER_VOXEL_GI
	if (bool(instances.data[instance_index].flags & INSTANCE_FLAGS_USE_VOXEL_GI)) { // process voxel_gi_instances
		uint index1 = instances.data[instance_index].gi_offset & 0xFFFF;
		uint index2 = instances.data[instance_index].gi_offset >> 16;
		voxel_gi_buffer.x = index1 & 0xFFu;
		voxel_gi_buffer.y = index2 & 0xFFu;
	} else {
		voxel_gi_buffer.x = 0xFF;
		voxel_gi_buffer.y = 0xFF;
	}
#endif

#ifdef MODE_RENDER_PT_SIGNALS
	vec3 pt_albedo = clamp(albedo, vec3(0.0), vec3(1.0));
	float pt_metallic = clamp(metallic, 0.0, 1.0);
	pt_albedo_metallic_output_buffer = vec4(pt_albedo, pt_metallic);
	vec3 pt_f0 = mix(vec3(0.16 * specular * specular), pt_albedo, pt_metallic);
	pt_specular_f0_output_buffer = vec4(clamp(pt_f0, vec3(0.0), vec3(1.0)), clamp(roughness, 0.0, 1.0));
#endif

#endif //MODE_RENDER_NORMAL_ROUGHNESS

//nothing happens, so a tree-ssa optimizer will result in no fragment shader :)
#else

	// multiply by albedo
#ifdef DIRECT_DIFFUSE_WEIGHTED
	diffuse_light *= direct_diffuse_weight;
#else
	diffuse_light *= albedo; // ambient must be multiplied by albedo at the end
#endif

	// apply direct light AO
	diffuse_light *= ao;
	direct_specular_light *= ao;

	// apply metallic
#ifndef DIRECT_DIFFUSE_WEIGHTED
	diffuse_light *= 1.0 - metallic;
#endif
#ifndef INDIRECT_DIFFUSE_WEIGHT_USED
	ambient_light *= 1.0 - metallic;
#endif

#ifndef FOG_DISABLED
	//restore fog
	fog = vec4(unpackHalf2x16(fog_rg), unpackHalf2x16(fog_ba));
#endif //!FOG_DISABLED

#ifdef MODE_UNSHADED
	vec3 output_emission = albedo;
#else
	vec3 output_emission = emission;
#endif

#ifdef MODE_BOUNCE_SOURCE
#ifdef DEPTH_USED
	float bounce_depth = gl_FragDepth;
#else
	float bounce_depth = gl_FragCoord.z;
#endif
	vec3 bounce_diffuse = diffuse_light;
#ifdef INDIRECT_DIFFUSE_WEIGHT_USED
	bounce_diffuse /= clamp(indirect_diffuse_weight / max(albedo, vec3(1e-3)), vec3(0.25), vec3(1.0));
#endif
	bounce_source = vec4(bounce_diffuse + bounce_gi_light * albedo * (1.0 - metallic) + output_emission * emission_bounce_weight, (bounce_depth * projection_matrix[3][3] - projection_matrix[3][2]) / (bounce_depth * projection_matrix[2][3] - projection_matrix[2][2]));
#endif
#ifdef MODE_REFLECTION_SOURCE
#ifdef DEPTH_USED
	float source_depth = gl_FragDepth;
#else
	float source_depth = gl_FragCoord.z;
#endif
	reflection_source = vec4(output_emission + ambient_light + diffuse_light + direct_specular_light + source_specular_light, (source_depth * projection_matrix[3][3] - projection_matrix[3][2]) / (source_depth * projection_matrix[2][3] - projection_matrix[2][2]));
#endif

#ifdef MODE_SEPARATE_SPECULAR

#ifdef MODE_UNSHADED
	diffuse_buffer = vec4(albedo.rgb, 0.0);
	specular_buffer = vec4(vec3(0.0), clamp(temporal_reactive, 0.0, 1.0) * (1.0 - scene_data.pass_alpha_multiplier));
#ifdef SSS_RADIUS_OUTPUT
	sss_radius_buffer = vec4(0.0);
#endif

#else

	bool sss_emission_unblurred = sss_strength > 0.0 && max(sss_radius.r, max(sss_radius.g, sss_radius.b)) > 0.0;
	vec3 diffuse_emission = sss_emission_unblurred ? vec3(0.0) : emission;
	vec3 specular_emission = sss_emission_unblurred ? emission : vec3(0.0);
#ifdef SSS_MODE_SKIN
	sss_strength = -sss_strength;
#endif
	diffuse_buffer = vec4(diffuse_emission + diffuse_light + ambient_light, sss_strength);
	specular_buffer = vec4(direct_specular_light + indirect_specular_light + specular_emission, clamp(temporal_reactive, 0.0, 1.0) * (1.0 - scene_data.pass_alpha_multiplier));
#ifdef SSS_RADIUS_OUTPUT
	sss_radius_buffer = vec4(max(sss_radius, vec3(0.0)), 0.0);
#endif
#endif

#ifndef FOG_DISABLED
	diffuse_buffer.rgb = diffuse_buffer.rgb * fog.a + fog.rgb;
	specular_buffer.rgb = specular_buffer.rgb * fog.a;
#endif //!FOG_DISABLED

	if (sc_debug_lighting_component() != 0u) {
		diffuse_buffer.rgb = debug_lighting_component(sc_debug_lighting_component(), diffuse_light, direct_specular_light, ambient_light, indirect_specular_light, output_emission, fog, ssr_confidence, persistent_ao, specular_source, ambient_source, surfel_coverage.y, reflection_debug);
		specular_buffer.rgb = vec3(0.0);
	}
#ifdef DIRECT_RESAMPLED_ROUTE
	if (sc_use_direct_resampled() && direct_no_layer) {
		diffuse_buffer.rgb = vec3(16384.0, 0.0, 16384.0);
		specular_buffer.rgb = vec3(0.0);
	}
#endif

#else //MODE_SEPARATE_SPECULAR

	alpha = alpha * scene_data.pass_alpha_multiplier + clamp(temporal_reactive, 0.0, 1.0) * (1.0 - scene_data.pass_alpha_multiplier);

#ifdef MODE_UNSHADED
	frag_color = vec4(albedo, alpha);
#else
	frag_color = vec4(emission + ambient_light + diffuse_light + direct_specular_light + indirect_specular_light, alpha);
//frag_color = vec4(1.0);
#endif //USE_NO_SHADING

#ifndef FOG_DISABLED
	frag_color.rgb = frag_color.rgb * fog.a + fog.rgb;
#endif //!FOG_DISABLED

	if (sc_debug_lighting_component() != 0u) {
		frag_color.rgb = debug_lighting_component(sc_debug_lighting_component(), diffuse_light, direct_specular_light, ambient_light, indirect_specular_light, output_emission, fog, ssr_confidence, persistent_ao, specular_source, ambient_source, surfel_coverage.y, reflection_debug);
	}
#ifdef DIRECT_RESAMPLED_ROUTE
	if (sc_use_direct_resampled() && direct_no_layer) {
		frag_color.rgb = vec3(16384.0, 0.0, 16384.0);
	}
#endif

#if defined(PREMUL_ALPHA_USED) && !defined(MODE_RENDER_DEPTH)
	frag_color.rgb *= premul_alpha;
#endif //PREMUL_ALPHA_USED

	if (fade_blended) {
		frag_color.a = dithered_fade_alpha;
	}

#endif //MODE_SEPARATE_SPECULAR

#endif //MODE_RENDER_DEPTH
#ifdef MOTION_VECTORS
	vec4 motion_position = screen_position;
	vec4 motion_prev_position = prev_screen_position;
#ifdef DEPTH_USED
	{
		mat4 motion_projection = projection_matrix;
		mat4 motion_prev_projection = motion_prev_projection_matrix();
		float motion_z = (motion_projection[3][2] - gl_FragDepth * motion_projection[3][3]) / (gl_FragDepth * motion_projection[2][3] - motion_projection[2][2]);
		vec3 motion_ray = vertex_interp - eye_offset;
		vec3 motion_offset = motion_projection[2][3] != 0.0 ? motion_ray * ((motion_z - eye_offset.z) / motion_ray.z - 1.0) : vec3(0.0, 0.0, motion_z - vertex_interp.z);
		mat3 motion_prev_view = transpose(mat3(scene_data_block.prev_data.view_matrix[0].xyz, scene_data_block.prev_data.view_matrix[1].xyz, scene_data_block.prev_data.view_matrix[2].xyz));
		mat3 motion_prev_model = transpose(mat3(instances.data[instance_index].prev_transform[0].xyz, instances.data[instance_index].prev_transform[1].xyz, instances.data[instance_index].prev_transform[2].xyz));
		vec3 motion_prev_offset = motion_prev_view * (motion_prev_model * (inverse(mat3(read_model_matrix)) * (mat3(inv_view_matrix) * motion_offset)));
		motion_position += motion_projection * vec4(motion_offset, 0.0);
		motion_prev_position += motion_prev_projection * vec4(motion_prev_offset, 0.0);
	}
#endif
	vec2 position_clip = (motion_position.xy / motion_position.w) - scene_data.taa_jitter;
	vec2 prev_position_clip = (motion_prev_position.xy / motion_prev_position.w) - scene_data_block.prev_data.taa_jitter;

	vec2 position_uv = position_clip * vec2(0.5, 0.5);
	vec2 prev_position_uv = prev_position_clip * vec2(0.5, 0.5);

#ifdef TEMPORAL_METADATA
	motion_vector = vec4(prev_position_uv - position_uv, temporal_mask, temporal_id);
#else
	motion_vector = prev_position_uv - position_uv;
#endif
	reactive_output = clamp(temporal_reactive, 0.0, 1.0);
#endif
#if defined(DEPTH_USED) && !defined(MODE_RENDER_DEPTH)
	gl_FragDepth = min(gl_FragDepth * 1.00001, 1.0);
#endif
}

void main() {
#ifdef UBERSHADER
	bool front_facing = gl_FrontFacing;
	if (uc_cull_mode() == POLYGON_CULL_BACK && !front_facing) {
		discard;
	} else if (uc_cull_mode() == POLYGON_CULL_FRONT && front_facing) {
		discard;
	}
#endif
#ifdef MODE_DUAL_PARABOLOID

	if (dp_clip > 0.0) {
		discard;
	}
#endif

	fragment_shader(scene_data_block.data);
}
