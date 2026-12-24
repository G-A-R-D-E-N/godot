#define VGEO_VISBUF_MAX_VERTICES 64u
#define VGEO_VISBUF_MAX_TRIANGLES 128u
#define VGEO_VISBUF_TILE_SIZE 8u
#define VGEO_VISBUF_MAX_MAT_BUCKETS 64u
#define VGEO_VISBUF_SUBPIXEL_BITS 8
#define VGEO_BIN_SIZE_CLASSES 4u
#define VGEO_BIN_TRIANGLE_STEP 32u
#define VGEO_VISBUF_SUBPIXEL_SCALE 256.0

#ifdef VGEO_COMPACT_GEOMETRY
#define VGEO_HAS_CONES

struct StoredMeshlet {
	vec4 lod_bounds;
	vec4 parent_lod_bounds;
	vec4 surface_sphere;
	float lod_error;
	float parent_error;
	uint bound_center;
	float bound_radius;
	uint vertex_offset;
	uint triangle_offset;
	uint counts;
	uint base_x_step;
	uint base_y_uv_step;
	uint base_z_cone_sine;
	uint uv_base_x_cone_x;
	uint uv_base_y_cone_y;
};

struct MeshletDesc {
	vec4 bound_sphere;
	vec4 surface_sphere;
	vec4 lod_bounds;
	vec4 parent_lod_bounds;
	vec4 cone;
	uvec3 position_bits;
	uint position_offset;
	ivec3 position_base;
	float position_step;
	ivec2 uv_base;
	float uv_step;
	uint position_stride;
	uint color_offset;
	uint color_stride;
	uint color_fill;
	uint vertex_offset;
	uint triangle_offset;
	uint vertex_count;
	uint triangle_count;
	float lod_error;
	float parent_error;
	uint material_id;
};

#define StoredVertex uint
#define vgeo_get_triangle_count(m_stored) (((m_stored).counts >> 7u) & 127u)
#define vgeo_get_material_id(m_stored) 0u
#else
struct MeshletDesc {
	vec4 bound_sphere;
	vec4 surface_sphere;
	vec4 lod_bounds;
	vec4 parent_lod_bounds;
	vec4 position_grid;
	vec4 uv_range;
	uint vertex_offset;
	uint triangle_offset;
	uint vertex_count;
	uint triangle_count;
	float lod_error;
	float parent_error;
	uint material_id;
	uint page_id;
};

#define StoredMeshlet MeshletDesc
#define StoredVertex PackedVertex
#define vgeo_load_meshlet(m_stored) (m_stored)
#define vgeo_get_triangle_count(m_stored) (m_stored).triangle_count
#define vgeo_get_material_id(m_stored) (m_stored).material_id
#endif

struct VisbufPlacement {
	vec4 rows[3];
	vec4 low_origin_scale;
};

struct VisbufView {
	mat4 projection;
	mat4 rotation;
	vec4 camera_high;
	vec4 camera_low;
};

struct VisbufSurfaceBatch {
	uint meshlet_offset;
	uint meshlet_count;
	uint placement_offset;
	uint placement_count;
	uint material_id;
	uint draw_flags;
	uint instance_row;
	uint bin;
};

#define VGEO_DRAW_DOUBLE_SIDED 1u
#define VGEO_DRAW_ALPHA_CLIP 2u
#define VGEO_DRAW_DEPTH_OFFSET 4u
#define VGEO_MATERIAL_VERTEX_ALPHA 512u

#define VGEO_DEPTH_RANK_MASK 63u

#define VGEO_DRAW_SIZE_CLASSES 8u
#define VGEO_DRAW_TRIANGLE_STEP 16u
#define VGEO_DRAW_DISTANCE_STEPS 6u
#define VGEO_DRAW_KIND_LISTS (VGEO_DRAW_DISTANCE_STEPS * VGEO_DRAW_SIZE_CLASSES)
#define VGEO_DRAW_LISTS (4u * VGEO_DRAW_KIND_LISTS)

float vgeo_get_vertex_alpha(uint p_color) {
	return float(p_color >> 24u) * (1.0 / 255.0);
}

float vgeo_get_pull(uint p_depth_offset) {
	return 1.0 - float(p_depth_offset) * 0.0001;
}

float vgeo_get_fade(uint p_draw_flags) {
	return float((p_draw_flags >> 8u) & 0xFFFFu) * (1.0 / 65535.0);
}

vec3 vgeo_place(VisbufPlacement p_placement, vec3 p_local) {
	vec4 v = vec4(p_local, 1.0);
	return vec3(dot(p_placement.rows[0], v), dot(p_placement.rows[1], v), dot(p_placement.rows[2], v));
}

float vgeo_get_scale(VisbufPlacement p_placement) {
	return abs(p_placement.low_origin_scale.w);
}

bool vgeo_is_mirrored(VisbufPlacement p_placement) {
	return p_placement.low_origin_scale.w < 0.0;
}

vec4 vgeo_project_vertex(VisbufPlacement p_placement, VisbufView p_view, vec3 p_local, float p_pull) {
	precise vec3 high = vec3(p_placement.rows[0].w, p_placement.rows[1].w, p_placement.rows[2].w);
	precise vec3 sum = high + p_view.camera_high.xyz;
	precise vec3 part = sum - high;
	precise vec3 rest = sum - part;
	precise vec3 lost_high = high - rest;
	precise vec3 lost_camera = p_view.camera_high.xyz - part;
	precise vec3 lost = lost_high + lost_camera;
	precise vec3 low = p_placement.low_origin_scale.xyz + p_view.camera_low.xyz;
	precise vec3 small = lost + low;
	precise vec3 origin = sum + small;

	vec3 rx = p_view.rotation[0].xyz;
	vec3 ry = p_view.rotation[1].xyz;
	vec3 rz = p_view.rotation[2].xyz;
	precise vec3 cx = rx * p_placement.rows[0].x + ry * p_placement.rows[1].x + rz * p_placement.rows[2].x;
	precise vec3 cy = rx * p_placement.rows[0].y + ry * p_placement.rows[1].y + rz * p_placement.rows[2].y;
	precise vec3 cz = rx * p_placement.rows[0].z + ry * p_placement.rows[1].z + rz * p_placement.rows[2].z;
	precise vec3 co = rx * origin.x + ry * origin.y + rz * origin.z;
	precise vec3 seen = cx * p_local.x + cy * p_local.y + cz * p_local.z + co;
	precise vec3 pulled = seen * p_pull;
	precise vec4 clip = p_view.projection[0] * pulled.x + p_view.projection[1] * pulled.y + p_view.projection[2] * pulled.z + p_view.projection[3];
	return clip;
}

#ifdef VGEO_COMPACT_GEOMETRY
struct PackedVertex {
	uvec3 position_words;
	uint position_shift;
	uint normal_tangent;
	uint uv;
	uint color_rgba8;
};
#else
struct PackedVertex {
	uint position_low;
	uint position_high;
	uint normal_tangent;
	uint uv;
	uint color_rgba8;
};
#endif

struct ResidentVertex {
	vec3 position;
	vec3 normal;
	vec3 tangent;
	float tangent_sign;
	vec2 uv;
	uint color_rgba8;
};

struct VisbufClusterRef {
	uint meshlet_index;
	uint placement_index;
	uint draw_flags;
	uint material_id;
	uint batch_index;
};

struct VisbufSortedCluster {
	uint meshlet_index;
	uint placement_index;
	uint instance_row;
	uint draw_flags;
};

struct HwIndirectDrawCmd {
	uint vertex_count;
	uint instance_count;
	uint first_vertex;
	uint first_instance;
};

struct SwDispatchIndirectCmd {
	uint x;
	uint y;
	uint z;
	uint pad0;
};

struct VisbufMaterialDesc {
	vec4 base_color_factor;
	vec4 metallic_roughness_emissive;
	vec4 uv_scale_offset;
	uint albedo_tex_index;
	uint normal_tex_index;
	uint orm_tex_index;
	uint flags;
	vec4 specular_color_ior;
	vec2 specular_weight_range;
	uint spec_tex_index;
	uint extra_flags;
	uint feedback_index;
	float specular_ior_min;
	float metalness_min;
	uint pad0;
};

#define VGEO_MAX_TEXTURES 16384

struct VisbufBarycentrics {
	vec3 bary;
	vec3 dbary_dx;
	vec3 dbary_dy;
	bool valid;
};

uint vgeo_pack_payload32(uint p_visible_cluster_id, uint p_tri_id) {
	return ((p_visible_cluster_id & 0x1FFFFFFu) << 7u) | (p_tri_id & 0x7Fu);
}

uint vgeo_unpack_cluster_id(uint p_payload) {
	return (p_payload >> 7u) & 0x1FFFFFFu;
}

uint vgeo_unpack_tri_id(uint p_payload) {
	return p_payload & 0x7Fu;
}

#ifdef USE_INT64_ATOMIC
uint64_t vgeo_pack_vis64(float p_reverse_z_depth, uint p_visible_cluster_id, uint p_tri_id) {
	uint depth_bits = floatBitsToUint(clamp(p_reverse_z_depth, 0.0, 1.0));
	uint payload = vgeo_pack_payload32(p_visible_cluster_id, p_tri_id);
	return (uint64_t(depth_bits) << 32ul) | uint64_t(payload);
}

float vgeo_unpack_vis64_depth(uint64_t p_packed) {
	return uintBitsToFloat(uint(p_packed >> 32ul));
}

uint vgeo_unpack_vis64_payload(uint64_t p_packed) {
	return uint(p_packed & 0xFFFFFFFFul);
}
#endif

uint vgeo_read_packed_u8(uint p_byte_offset, uint p_word0, uint p_word1) {
	uint shift = (p_byte_offset & 3u) * 8u;
	return (p_word0 >> shift) & 0xFFu;
}

VisbufBarycentrics vgeo_compute_barycentrics(vec4 p_clip0, vec4 p_clip1, vec4 p_clip2, vec2 p_pixel_ndc, vec2 p_inv_viewport) {
	VisbufBarycentrics res;
	res.bary = vec3(1.0, 0.0, 0.0);
	res.dbary_dx = vec3(0.0);
	res.dbary_dy = vec3(0.0);
	res.valid = false;

	vec3 c0 = p_clip0.xyw;
	vec3 c1 = p_clip1.xyw;
	vec3 c2 = p_clip2.xyw;

	vec3 n0 = cross(c1, c2);
	vec3 n1 = cross(c2, c0);
	vec3 n2 = cross(c0, c1);

	vec3 p = vec3(p_pixel_ndc, 1.0);
	vec3 e = vec3(dot(n0, p), dot(n1, p), dot(n2, p));
	float sum_e = e.x + e.y + e.z;
	if (abs(sum_e) <= 1e-12) {
		return res;
	}
	float inv_sum_e = 1.0 / sum_e;
	vec3 bary = e * inv_sum_e;

	vec2 ndc_step = 2.0 * p_inv_viewport;
	vec3 de_dx = vec3(n0.x, n1.x, n2.x) * ndc_step.x;
	vec3 de_dy = vec3(n0.y, n1.y, n2.y) * ndc_step.y;
	float dsum_dx = de_dx.x + de_dx.y + de_dx.z;
	float dsum_dy = de_dy.x + de_dy.y + de_dy.z;

	vec3 clamped_bary = clamp(bary, vec3(0.0), vec3(1.0));
	float cb_sum = clamped_bary.x + clamped_bary.y + clamped_bary.z;
	res.bary = (cb_sum > 1e-6) ? (clamped_bary / cb_sum) : bary;
	res.dbary_dx = (de_dx - bary * dsum_dx) * inv_sum_e;
	res.dbary_dy = (de_dy - bary * dsum_dy) * inv_sum_e;
	res.valid = true;
	return res;
}

vec2 vgeo_oct_encode_normal(vec3 p_n) {
	vec3 n = p_n / (abs(p_n.x) + abs(p_n.y) + abs(p_n.z) + 1e-6);
	vec2 enc = n.xy;
	if (n.z < 0.0) {
		vec2 s = vec2(enc.x >= 0.0 ? 1.0 : -1.0, enc.y >= 0.0 ? 1.0 : -1.0);
		enc = (1.0 - abs(enc.yx)) * s;
	}
	return enc * 0.5 + 0.5;
}

vec3 vgeo_oct_decode_unit(vec2 p_e) {
	vec3 v = vec3(p_e, 1.0 - abs(p_e.x) - abs(p_e.y));
	if (v.z < 0.0) {
		vec2 s = vec2(v.x >= 0.0 ? 1.0 : -1.0, v.y >= 0.0 ? 1.0 : -1.0);
		v.xy = (1.0 - abs(v.yx)) * s;
	}
	return normalize(v);
}

void vgeo_unpack_frame(uint p_packed, float p_angle, out vec3 r_normal, out vec3 r_tangent) {
	vec2 oct = (vec2(p_packed & 2047u, (p_packed >> 11u) & 2047u) - 1023.0) * (1.0 / 1023.0);
	float side = 1.0 - abs(oct.x) - abs(oct.y) > -0.5 / 1023.0 ? 1.0 : -1.0;
	vec3 n = vgeo_oct_decode_unit(oct);
	float a = -1.0 / (side + n.z);
	float b = n.x * n.y * a;
	r_normal = n;
	r_tangent = vec3(1.0 + side * n.x * n.x * a, side * b, -side * n.x) * cos(p_angle) + vec3(b, side + n.y * n.y * a, -n.y) * sin(p_angle);
}

#ifdef VGEO_COMPACT_GEOMETRY
uint vgeo_pick_bits(uvec3 p_words, uint p_first, uint p_count) {
	uint word = p_first >> 5u;
	uint shift = p_first & 31u;
	return ((p_words[word] >> shift) | ((p_words[min(word + 1u, 2u)] << 1u) << (31u - shift))) & ((1u << p_count) - 1u);
}

uint vgeo_get_position_word(uint p_offset, uint p_stride, uint p_vertex, uint p_word) {
	uint first = p_vertex * p_stride;
	return p_offset + min((first >> 5u) + p_word, (first + p_stride - 1u) >> 5u);
}

#define vgeo_load_corner(m_words, m_meshlet, m_triangle, m_corner) \
	vgeo_pick_bits(uvec3(m_words[(m_meshlet).triangle_offset + (((m_triangle) * 18u + (m_corner) * 6u) >> 5u)], \
						   m_words[(m_meshlet).triangle_offset + (((m_triangle) * 18u + (m_corner) * 6u + 5u) >> 5u)], 0u), \
			((m_triangle) * 18u + (m_corner) * 6u) & 31u, 6u)

#define vgeo_load_vertex(m_words, m_meshlet, m_vertex) \
	PackedVertex(uvec3(m_words[vgeo_get_position_word((m_meshlet).position_offset, (m_meshlet).position_stride, m_vertex, 0u)], \
						 m_words[vgeo_get_position_word((m_meshlet).position_offset, (m_meshlet).position_stride, m_vertex, 1u)], \
						 m_words[vgeo_get_position_word((m_meshlet).position_offset, (m_meshlet).position_stride, m_vertex, 2u)]), \
			((m_vertex) * (m_meshlet).position_stride) & 31u, \
			m_words[(m_meshlet).vertex_offset + (m_vertex) * 2u], \
			m_words[(m_meshlet).vertex_offset + (m_vertex) * 2u + 1u], \
			m_words[(m_meshlet).color_offset + (m_vertex) * (m_meshlet).color_stride] | (m_meshlet).color_fill)

MeshletDesc vgeo_load_meshlet(StoredMeshlet p_stored) {
	MeshletDesc meshlet;
	uvec3 bits = (uvec3(p_stored.counts) >> uvec3(14u, 19u, 24u)) & uvec3(31u);
	bool has_color = (p_stored.counts & 0x20000000u) != 0u;
	uint vertex_count = p_stored.counts & 127u;
	ivec3 base = ivec3(uvec3(p_stored.base_x_step, p_stored.base_y_uv_step, p_stored.base_z_cone_sine) << 8u) >> 8;
	float position_step = uintBitsToFloat((p_stored.base_x_step >> 24u) << 23u);
	vec3 center = vec3(uvec3(p_stored.bound_center, p_stored.bound_center >> 10u, p_stored.bound_center >> 20u) & uvec3(1023u)) * (1.0 / 1023.0);
	uint cone_sine = p_stored.base_z_cone_sine >> 24u;
	vec2 cone_oct = (vec2(p_stored.uv_base_x_cone_x >> 24u, p_stored.uv_base_y_cone_y >> 24u) - 127.0) * (1.0 / 127.0);

	meshlet.bound_sphere = vec4((vec3(base) + center * vec3((uvec3(1u) << bits) - uvec3(1u))) * position_step, p_stored.bound_radius);
	meshlet.surface_sphere = p_stored.surface_sphere;
	meshlet.lod_bounds = p_stored.lod_bounds;
	meshlet.parent_lod_bounds = p_stored.parent_lod_bounds;
	meshlet.cone = vec4(vgeo_oct_decode_unit(cone_oct), cone_sine == 255u ? 2.0 : float(cone_sine) * (1.0 / 254.0));
	meshlet.position_bits = bits;
	meshlet.position_offset = p_stored.vertex_offset + vertex_count * (has_color ? 3u : 2u);
	meshlet.position_base = base;
	meshlet.position_step = position_step;
	meshlet.uv_base = ivec2(uvec2(p_stored.uv_base_x_cone_x, p_stored.uv_base_y_cone_y) << 8u) >> 8;
	meshlet.uv_step = uintBitsToFloat((p_stored.base_y_uv_step >> 24u) << 23u);
	meshlet.position_stride = bits.x + bits.y + bits.z;
	meshlet.color_offset = p_stored.vertex_offset + (has_color ? vertex_count * 2u : 0u);
	meshlet.color_stride = has_color ? 1u : 0u;
	meshlet.color_fill = has_color ? 0u : 0xFFFFFFFFu;
	meshlet.vertex_offset = p_stored.vertex_offset;
	meshlet.triangle_offset = p_stored.triangle_offset;
	meshlet.vertex_count = vertex_count;
	meshlet.triangle_count = vgeo_get_triangle_count(p_stored);
	meshlet.lod_error = p_stored.lod_error;
	meshlet.parent_error = p_stored.parent_error;
	meshlet.material_id = 0u;
	return meshlet;
}

bool vgeo_faces_away(MeshletDesc p_meshlet, VisbufPlacement p_placement, vec3 p_camera) {
	mat3 turn = transpose(mat3(p_placement.rows[0].xyz, p_placement.rows[1].xyz, p_placement.rows[2].xyz));
	if (p_meshlet.cone.w > 1.0 || abs(determinant(turn)) < 1e-12) {
		return false;
	}
	mat3 back = inverse(turn);
	vec3 seen_from = abs(p_camera);
	float slack = max(max(seen_from.x, seen_from.y), seen_from.z) * 5e-7 * sqrt(dot(back[0], back[0]) + dot(back[1], back[1]) + dot(back[2], back[2]));
	vec3 away = p_meshlet.bound_sphere.xyz - back * (p_camera - vec3(p_placement.rows[0].w, p_placement.rows[1].w, p_placement.rows[2].w));
	return dot(away, p_meshlet.cone.xyz) >= p_meshlet.cone.w * length(away) + p_meshlet.bound_sphere.w + slack;
}

vec3 vgeo_unpack_position(PackedVertex p_vertex, MeshletDesc p_meshlet) {
	uvec3 bits = p_meshlet.position_bits;
	uvec3 steps = uvec3(vgeo_pick_bits(p_vertex.position_words, p_vertex.position_shift, bits.x), vgeo_pick_bits(p_vertex.position_words, p_vertex.position_shift + bits.x, bits.y), vgeo_pick_bits(p_vertex.position_words, p_vertex.position_shift + bits.x + bits.y, bits.z));
	precise vec3 position = vec3(p_meshlet.position_base + ivec3(steps)) * p_meshlet.position_step;
	return position;
}

vec2 vgeo_unpack_uv(PackedVertex p_vertex, MeshletDesc p_meshlet) {
	return vec2(p_meshlet.uv_base + ivec2(p_vertex.uv & 0xFFFFu, p_vertex.uv >> 16u)) * p_meshlet.uv_step;
}

ResidentVertex vgeo_unpack_vertex(PackedVertex p_vertex, MeshletDesc p_meshlet) {
	ResidentVertex vertex;
	vertex.position = vgeo_unpack_position(p_vertex, p_meshlet);
	vgeo_unpack_frame(p_vertex.normal_tangent, float((p_vertex.normal_tangent >> 22u) & 511u) * (6.28318530717958647692 / 512.0), vertex.normal, vertex.tangent);
	vertex.tangent_sign = (p_vertex.normal_tangent & 0x80000000u) != 0u ? 1.0 : -1.0;
	vertex.uv = vgeo_unpack_uv(p_vertex, p_meshlet);
	vertex.color_rgba8 = p_vertex.color_rgba8;
	return vertex;
}
#else
#define vgeo_load_corner(m_words, m_meshlet, m_triangle, m_corner) \
	vgeo_read_packed_u8((m_meshlet).triangle_offset + (m_triangle) * 3u + (m_corner), m_words[((m_meshlet).triangle_offset + (m_triangle) * 3u + (m_corner)) >> 2u], 0u)

#define vgeo_load_vertex(m_vertices, m_meshlet, m_vertex) m_vertices[(m_meshlet).vertex_offset + (m_vertex)]

vec3 vgeo_unpack_position(PackedVertex p_vertex, MeshletDesc p_meshlet) {
	uvec3 steps = uvec3(p_vertex.position_low & 0x1FFFFFu, (p_vertex.position_low >> 21u) | ((p_vertex.position_high & 0x3FFu) << 11u), (p_vertex.position_high >> 10u) & 0x1FFFFFu);
	precise vec3 position = p_meshlet.position_grid.xyz + vec3(steps) * p_meshlet.position_grid.w;
	return position;
}

vec2 vgeo_unpack_uv(PackedVertex p_vertex, MeshletDesc p_meshlet) {
	return p_meshlet.uv_range.xy + vec2(p_vertex.uv & 0xFFFFu, p_vertex.uv >> 16u) * p_meshlet.uv_range.zw;
}

ResidentVertex vgeo_unpack_vertex(PackedVertex p_vertex, MeshletDesc p_meshlet) {
	ResidentVertex vertex;
	vertex.position = vgeo_unpack_position(p_vertex, p_meshlet);
	vgeo_unpack_frame(p_vertex.normal_tangent, float(p_vertex.normal_tangent >> 22u) * (6.28318530717958647692 / 1024.0), vertex.normal, vertex.tangent);
	vertex.tangent_sign = (p_vertex.position_high & 0x80000000u) != 0u ? 1.0 : -1.0;
	vertex.uv = vgeo_unpack_uv(p_vertex, p_meshlet);
	vertex.color_rgba8 = p_vertex.color_rgba8;
	return vertex;
}
#endif
