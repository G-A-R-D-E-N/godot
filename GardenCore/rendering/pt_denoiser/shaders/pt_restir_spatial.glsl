#[compute]

#version 450

#VERSION_DEFINES

#ifdef PT_RESTIR_VISIBILITY
#extension GL_EXT_samplerless_texture_functions : enable
#endif

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

struct PtRestirReservoir {
	vec4 pos_dist;
	vec4 norm_phat;
	vec4 rad_m;
	vec4 meta;
};

layout(set = 0, binding = 0) uniform texture2D depth_tex;
layout(set = 0, binding = 1) uniform texture2D normal_roughness_tex;
layout(set = 0, binding = 2) uniform texture2D in_diffuse_rad_dist;
layout(set = 0, binding = 3) uniform texture2D in_specular_rad_dist;
layout(set = 0, binding = 4) uniform sampler nearest_sampler;

layout(set = 0, binding = 5, std430) readonly buffer TemporalReservoirBuffer {
	PtRestirReservoir temporal_reservoirs[];
};

layout(set = 0, binding = 6, std430) writeonly buffer OutSpatialReservoirBuffer {
	PtRestirReservoir out_reservoirs[];
};

layout(rgba16f, set = 0, binding = 7) uniform restrict writeonly image2D out_diffuse_rad_dist;
layout(rgba16f, set = 0, binding = 8) uniform restrict writeonly image2D out_specular_rad_dist;

layout(set = 0, binding = 9, std140) uniform PtRestirParams {
	mat4 inv_proj;
	mat4 inv_view;
	mat4 prev_view_proj;
	vec2 inv_size;
	uint width;
	uint height;
	uint frame_index;
	uint has_initial_reservoirs;
	uint has_history;
	float spatial_radius;
	float max_temporal_m;
	float max_spatial_m;
	float depth_threshold;
	float normal_threshold;
}
params;

#ifdef PT_RESTIR_VISIBILITY
#define RAY_SCENE_SET 1
#define RAY_SCENE_HIT_SHADE_PT_ONLY
#include "../../gi_stack/shaders/ray_scene_inc.glsl"
#endif

const float PI = 3.14159265359;
const int SPATIAL_TAPS = 4;

uint pt_hash_u32(uint v) {
	v ^= v >> 16;
	v *= 0x7feb352du;
	v ^= v >> 15;
	v *= 0x846ca68bu;
	v ^= v >> 16;
	return v;
}

float pt_rand01(inout uint state) {
	state = pt_hash_u32(state);
	return float(state & 0x00ffffffu) * (1.0 / 16777216.0);
}

float pt_luminance(vec3 c) {
	return dot(max(c, vec3(0.0)), vec3(0.2126, 0.7152, 0.0722));
}

vec3 pt_decode_oct_normal(vec2 f) {
	f = f * 2.0 - 1.0;
	vec3 n = vec3(f.x, f.y, 1.0 - abs(f.x) - abs(f.y));
	float t = max(-n.z, 0.0);
	n.xy += vec2(n.x >= 0.0 ? -t : t, n.y >= 0.0 ? -t : t);
	return normalize(n);
}

void pt_unpack_normal_roughness(vec4 nr, out vec3 view_normal, out float roughness) {
	vec3 vn = nr.xyz * 2.0 - 1.0;
	float len = length(vn);
	view_normal = len > 1e-4 ? (vn / len) : vec3(0.0, 0.0, 1.0);
	float r = nr.a;
	if (r > 0.5) {
		r = 1.0 - r;
	}
	roughness = clamp(r / (127.0 / 255.0), 0.04, 1.0);
}

vec3 pt_reconstruct_world_pos(vec2 uv, float depth) {
	vec4 clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
	vec4 view_pos = params.inv_proj * clip;
	view_pos.xyz /= max(abs(view_pos.w), 1e-6) * (view_pos.w < 0.0 ? -1.0 : 1.0);
	return (params.inv_view * vec4(view_pos.xyz, 1.0)).xyz;
}

float pt_eval_target(vec3 rad, vec3 n1, vec3 w_dir, float lobe_type, float roughness) {
	float lum = pt_luminance(rad);
	if (lum <= 1e-12) {
		return 0.0;
	}
	float ndotl = max(dot(n1, w_dir), 0.0);
	if (ndotl <= 1e-4) {
		return 0.0;
	}
	float lobe_gain = mix(ndotl / PI, max(ndotl, 0.15) / max(roughness * roughness, 0.04), step(0.5, lobe_type));
	return lum * min(lobe_gain, 64.0);
}

float pt_reconnection_jacobian(vec3 x1_p, vec3 x2, vec3 n2, float d_q, float cos_2q, out vec3 w_p, out float d_p, out float cos_2p) {
	vec3 v_p = x2 - x1_p;
	d_p = max(length(v_p), 1e-3);
	w_p = v_p / d_p;
	cos_2p = abs(dot(n2, -w_p));
	if (cos_2p <= 1e-3 || d_q <= 1e-3 || cos_2q <= 1e-3) {
		return 0.0;
	}
	float dist_ratio = (d_q * d_q) / (d_p * d_p);
	float j = (cos_2p / cos_2q) * dist_ratio;
	return clamp(j, 0.0, 10.0);
}

bool pt_combine_reservoir(inout PtRestirReservoir dst, PtRestirReservoir cand, float cand_weight, float new_phat, float new_dist, float new_cos2, inout uint rng) {
	dst.meta.y += cand_weight;
	dst.rad_m.w += cand.rad_m.w;
	if (cand_weight > 0.0 && pt_rand01(rng) * dst.meta.y < cand_weight) {
		dst.pos_dist = vec4(cand.pos_dist.xyz, new_dist);
		dst.norm_phat = vec4(cand.norm_phat.xyz, new_phat);
		dst.rad_m.rgb = cand.rad_m.rgb;
		dst.meta.z = cand.meta.z;
		dst.meta.w = new_cos2;
		return true;
	}
	return false;
}

void main() {
	uvec2 gid = gl_GlobalInvocationID.xy;
	if (gid.x >= params.width || gid.y >= params.height) {
		return;
	}
	ivec2 px = ivec2(gid);
	uint idx = gid.y * params.width + gid.x;
	vec2 uv = (vec2(gid) + 0.5) * params.inv_size;

	vec4 raw_diff = textureLod(sampler2D(in_diffuse_rad_dist, nearest_sampler), uv, 0.0);
	vec4 raw_spec = textureLod(sampler2D(in_specular_rad_dist, nearest_sampler), uv, 0.0);
	float depth = textureLod(sampler2D(depth_tex, nearest_sampler), uv, 0.0).r;
	if (depth <= 1e-6 || depth >= 1.0 - 1e-6) {
		out_reservoirs[idx] = temporal_reservoirs[idx];
		imageStore(out_diffuse_rad_dist, px, raw_diff);
		imageStore(out_specular_rad_dist, px, raw_spec);
		return;
	}

	uint rng = pt_hash_u32((idx ^ 0x9e3779b9u) + params.frame_index * 1664525u);
	vec3 view_n;
	float roughness;
	pt_unpack_normal_roughness(textureLod(sampler2D(normal_roughness_tex, nearest_sampler), uv, 0.0), view_n, roughness);
	vec3 world_pos = pt_reconstruct_world_pos(uv, depth);
	vec3 world_normal = normalize(mat3(params.inv_view) * view_n);

	PtRestirReservoir center = temporal_reservoirs[idx];
	PtRestirReservoir res;
	res.pos_dist = vec4(0.0);
	res.norm_phat = vec4(0.0, 1.0, 0.0, 0.0);
	res.rad_m = vec4(0.0);
	res.meta = vec4(0.0, 0.0, -1.0, 1.0);

	float m_c = max(center.rad_m.w, 1.0);
	float m_cur = 1.0;
	bool winner_is_neighbor = false;
	const float inv_taps = 1.0 / float(SPATIAL_TAPS);

	float base_angle = pt_rand01(rng) * (2.0 * PI);
	float radius = max(params.spatial_radius, 4.0);
	for (int i = 0; i < SPATIAL_TAPS; i++) {
		float angle = base_angle + float(i) * (2.0 * PI / float(SPATIAL_TAPS));
		float r = radius * sqrt(pt_rand01(rng));
		ivec2 q_px = px + ivec2(round(vec2(cos(angle), sin(angle)) * r));
		if (q_px.x < 0 || q_px.y < 0 || q_px.x >= int(params.width) || q_px.y >= int(params.height)) {
			continue;
		}
		vec2 q_uv = (vec2(q_px) + 0.5) * params.inv_size;
		float q_depth = textureLod(sampler2D(depth_tex, nearest_sampler), q_uv, 0.0).r;
		if (q_depth <= 1e-6 || q_depth >= 1.0 - 1e-6) {
			continue;
		}
		float depth_diff = abs(q_depth - depth) / max(depth, 1e-4);
		if (depth_diff >= params.depth_threshold) {
			continue;
		}
		vec3 q_vn;
		float q_rough;
		pt_unpack_normal_roughness(textureLod(sampler2D(normal_roughness_tex, nearest_sampler), q_uv, 0.0), q_vn, q_rough);
		if (dot(q_vn, view_n) <= params.normal_threshold || abs(q_rough - roughness) > 0.25) {
			continue;
		}

		uint q_idx = uint(q_px.y) * params.width + uint(q_px.x);
		PtRestirReservoir neigh = temporal_reservoirs[q_idx];
		float m_q = min(neigh.rad_m.w, params.max_temporal_m);
		neigh.rad_m.w = m_q;
		if (m_q <= 0.0) {
			continue;
		}
		if (neigh.meta.x > 0.0 && neigh.pos_dist.w > 1e-4 && neigh.meta.z >= -0.5) {
			vec3 w_p;
			float d_p;
			float cos_2p;
			float jacobian = pt_reconnection_jacobian(world_pos, neigh.pos_dist.xyz, neigh.norm_phat.xyz, neigh.pos_dist.w, neigh.meta.w, w_p, d_p, cos_2p);
			if (d_p < 0.35) {
				jacobian = 0.0;
			}
			float p_hat_p = pt_eval_target(neigh.rad_m.rgb, world_normal, w_p, neigh.meta.z, roughness);
			float p_neigh_at_p = p_hat_p * jacobian;
			float mis_neigh = inv_taps * (m_q * neigh.norm_phat.w) / max(m_q * neigh.norm_phat.w + m_c * p_neigh_at_p, 1e-12);
			float neigh_w = mis_neigh * p_neigh_at_p * neigh.meta.x;
			if (pt_combine_reservoir(res, neigh, neigh_w, p_hat_p, d_p, cos_2p, rng)) {
				winner_is_neighbor = true;
			}
		} else {
			res.rad_m.w += m_q;
		}

		if (center.meta.z >= -0.5 && center.norm_phat.w > 1e-12 && center.pos_dist.w > 1e-4) {
			vec3 q_pos = pt_reconstruct_world_pos(q_uv, q_depth);
			vec3 q_wn = normalize(mat3(params.inv_view) * q_vn);
			vec3 w_q;
			float d_q;
			float cos_2q;
			float j_pq = pt_reconnection_jacobian(q_pos, center.pos_dist.xyz, center.norm_phat.xyz, center.pos_dist.w, center.meta.w, w_q, d_q, cos_2q);
			float p_center_at_q = pt_eval_target(center.rad_m.rgb, q_wn, w_q, center.meta.z, q_rough) * j_pq;
			m_cur -= inv_taps * (m_q * p_center_at_q) / max(m_q * p_center_at_q + m_c * center.norm_phat.w, 1e-12);
		}
	}

	float center_w = max(m_cur, 0.0) * max(center.norm_phat.w * center.meta.x, 0.0);
	if (pt_combine_reservoir(res, center, center_w, center.norm_phat.w, center.pos_dist.w, center.meta.w, rng)) {
		winner_is_neighbor = false;
	}

	res.meta.x = (res.norm_phat.w > 1e-12) ? min(res.meta.y / res.norm_phat.w, 64.0) : 0.0;
	res.rad_m.w = min(res.rad_m.w, params.max_spatial_m);

#ifdef PT_RESTIR_VISIBILITY
	if (winner_is_neighbor && res.meta.x > 0.0 && res.pos_dist.w > 0.08 && res.pos_dist.w < 60000.0) {
		vec3 anchor_off = ray_scene.camera_to_anchor - params.inv_view[3].xyz;
		vec3 orig_a = world_pos + anchor_off + world_normal * 0.02;
		vec3 dst_a = res.pos_dist.xyz + anchor_off;
		vec3 delta_a = dst_a - orig_a;
		float d_len = length(delta_a);
		if (d_len > 0.06 && ray_scene_finite(orig_a) && ray_scene_finite(delta_a)) {
			RaySceneHit vis_hit;
			if (ray_scene_trace_masked_near(orig_a, delta_a / d_len, max(d_len - 0.04, 1e-4), true, false, 0u, RAY_SCENE_ALL_CASTERS, rng, 0.0, vis_hit)) {
				res = center;
				res.rad_m.w = min(res.rad_m.w, params.max_spatial_m);
			}
		}
	}
#endif

	out_reservoirs[idx] = res;

	vec3 resolved = vec3(0.0);
	float out_dist = raw_diff.a;
	if (res.meta.x > 0.0 && res.meta.z >= -0.5) {
		vec3 w_out = res.pos_dist.xyz - world_pos;
		float w_len = length(w_out);
		float cos_out = w_len > 1e-4 ? max(dot(world_normal, w_out / w_len), 0.0) : 0.0;
		float brdf_norm = res.meta.z > 0.5 ? 1.0 : (cos_out / PI);
		resolved = max(res.rad_m.rgb * (res.meta.x * brdf_norm), vec3(0.0));
		out_dist = res.pos_dist.w;
	}
	if (center.meta.y < -0.5 || (params.has_initial_reservoirs & 2u) != 0u) {
		resolved += max(raw_diff.rgb, vec3(0.0));
	}
	if (any(isnan(resolved)) || any(isinf(resolved))) {
		resolved = vec3(0.0);
	}
	bool is_spec = res.meta.z > 0.5;
	vec4 out_diff = is_spec ? raw_diff : vec4(resolved, out_dist);
	vec4 out_spec = is_spec ? vec4(resolved, out_dist) : raw_spec;
	imageStore(out_diffuse_rad_dist, px, out_diff);
	imageStore(out_specular_rad_dist, px, out_spec);
}
