#define VGEO_VISBUF_MAX_VERTICES 64u
#define VGEO_VISBUF_MAX_TRIANGLES 128u
#define VGEO_VISBUF_TILE_SIZE 8u
#define VGEO_VISBUF_MAX_MAT_BUCKETS 64u
#define VGEO_VISBUF_SUBPIXEL_BITS 8
#define VGEO_VISBUF_SUBPIXEL_SCALE 256.0

struct MeshletDesc {
	vec4 bound_sphere;
	vec4 normal_cone;
	vec4 lod_bounds;
	vec4 parent_lod_bounds;
	uint vertex_offset;
	uint triangle_offset;
	uint vertex_count;
	uint triangle_count;
	float lod_error;
	float parent_error;
	uint material_id;
	uint page_id;
};

struct MeshletInstanceDesc {
	mat4 model_matrix;
	vec4 scale_and_flags;
};

struct ResidentVertex {
	float px;
	float py;
	float pz;
	uint normal_oct;
	float u;
	float v;
	uint tangent_oct_sign;
	uint color_rgba8;
};

struct VisbufClusterRef {
	uint meshlet_index;
	uint instance_index;
	uint visible_cluster_id;
	uint material_id;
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
};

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

	if (p_clip0.w <= 1e-6 || p_clip1.w <= 1e-6 || p_clip2.w <= 1e-6) {
		return res;
	}

	vec3 inv_w = vec3(1.0 / p_clip0.w, 1.0 / p_clip1.w, 1.0 / p_clip2.w);
	vec2 ndc0 = p_clip0.xy * inv_w.x;
	vec2 ndc1 = p_clip1.xy * inv_w.y;
	vec2 ndc2 = p_clip2.xy * inv_w.z;

	float det = (ndc1.x - ndc0.x) * (ndc2.y - ndc0.y) - (ndc2.x - ndc0.x) * (ndc1.y - ndc0.y);
	if (abs(det) <= 1e-12) {
		return res;
	}
	float inv_det = 1.0 / det;

	vec3 d_lambda_dx = vec3(ndc1.y - ndc2.y, ndc2.y - ndc0.y, ndc0.y - ndc1.y) * inv_det;
	vec3 d_lambda_dy = vec3(ndc2.x - ndc1.x, ndc0.x - ndc2.x, ndc1.x - ndc0.x) * inv_det;

	vec2 p0 = p_pixel_ndc - ndc2;
	vec2 p1 = p_pixel_ndc - ndc0;
	float l0 = d_lambda_dx.x * p0.x + d_lambda_dy.x * p0.y;
	float l1 = d_lambda_dx.y * p1.x + d_lambda_dy.y * p1.y;
	float l2 = 1.0 - l0 - l1;
	vec3 lambda = vec3(l0, l1, l2);

	vec3 w_bary = lambda * inv_w;
	float sum_w = w_bary.x + w_bary.y + w_bary.z;
	if (abs(sum_w) <= 1e-12) {
		return res;
	}
	float inv_sum_w = 1.0 / sum_w;
	vec3 bary = w_bary * inv_sum_w;

	vec2 ndc_step = 2.0 * p_inv_viewport;
	vec3 dw_dx = d_lambda_dx * inv_w * ndc_step.x;
	vec3 dw_dy = d_lambda_dy * inv_w * ndc_step.y;
	float dsum_dx = dw_dx.x + dw_dx.y + dw_dx.z;
	float dsum_dy = dw_dy.x + dw_dy.y + dw_dy.z;

	res.bary = bary;
	res.dbary_dx = (dw_dx - bary * dsum_dx) * inv_sum_w;
	res.dbary_dy = (dw_dy - bary * dsum_dy) * inv_sum_w;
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

vec3 vgeo_unpack_oct_snorm16(uint p_packed) {
	return vgeo_oct_decode_unit(unpackSnorm2x16(p_packed));
}

vec3 vgeo_unpack_oct_tan15(uint p_packed, out float r_sign) {
	vec2 e = vec2(float(p_packed & 0x7FFFu), float((p_packed >> 15u) & 0x7FFFu)) * (2.0 / 32766.0) - 1.0;
	r_sign = (p_packed & 0x80000000u) != 0u ? 1.0 : -1.0;
	return vgeo_oct_decode_unit(e);
}
