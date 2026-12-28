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

float pt_unpack_roughness(float p_a) {
	float r = p_a > 0.5 ? (1.0 - p_a) : p_a;
	return clamp(r / (127.0 / 255.0), 0.04, 1.0);
}

vec3 pt_unpack_normal(vec3 p_xyz) {
	vec3 vn = p_xyz * 2.0 - 1.0;
	float len2 = dot(vn, vn);
	return len2 > 1e-8 ? (vn * inversesqrt(len2)) : vec3(0.0, 0.0, 1.0);
}

void pt_unpack_normal_roughness(vec4 nr, out vec3 view_normal, out float roughness) {
	view_normal = pt_unpack_normal(nr.xyz);
	roughness = pt_unpack_roughness(nr.a);
}

vec3 pt_reconstruct_world_pos(vec2 uv, float depth, mat3 inv_view3, vec3 cam_pos) {
	vec4 clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
	vec4 view_pos = params.inv_proj * clip;
	float inv_w = 1.0 / (max(abs(view_pos.w), 1e-6) * (view_pos.w < 0.0 ? -1.0 : 1.0));
	return inv_view3 * (view_pos.xyz * inv_w) + cam_pos;
}

float pt_eval_target_lum(float lum, vec3 n1, vec3 w_dir, float lobe_type, float roughness) {
	if (lum <= 1e-12) {
		return 0.0;
	}
	float ndotl = max(dot(n1, w_dir), 0.0);
	if (ndotl <= 1e-4) {
		return 0.0;
	}
	float lobe_gain = (lobe_type >= 0.5) ? (max(ndotl, 0.15) / max(roughness * roughness, 0.04)) : (ndotl * (1.0 / PI));
	return lum * min(lobe_gain, 64.0);
}

float pt_reconnection_jacobian(vec3 x1_p, vec3 x2, vec3 n2, float d_q, float cos_2q, out vec3 w_p, out float d_p, out float cos_2p) {
	if (d_q <= 1e-3 || cos_2q <= 1e-3) {
		w_p = vec3(0.0);
		d_p = 0.0;
		cos_2p = 0.0;
		return 0.0;
	}
	vec3 v_p = x2 - x1_p;
	float d_p2 = dot(v_p, v_p);
	if (d_p2 > 1e-6) {
		float inv_d_p = inversesqrt(d_p2);
		d_p = d_p2 * inv_d_p;
		w_p = v_p * inv_d_p;
	} else {
		d_p = 1e-3;
		w_p = v_p * 1000.0;
		d_p2 = 1e-6;
	}
	cos_2p = abs(dot(n2, -w_p));
	if (cos_2p <= 1e-3) {
		return 0.0;
	}
	float j = (cos_2p * (d_q * d_q)) / (cos_2q * d_p2);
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

	float depth = textureLod(sampler2D(depth_tex, nearest_sampler), uv, 0.0).r;
	if (depth <= 1e-6 || depth >= 1.0 - 1e-6) {
		vec4 raw_diff = textureLod(sampler2D(in_diffuse_rad_dist, nearest_sampler), uv, 0.0);
		vec4 raw_spec = textureLod(sampler2D(in_specular_rad_dist, nearest_sampler), uv, 0.0);
		out_reservoirs[idx] = temporal_reservoirs[idx];
		imageStore(out_diffuse_rad_dist, px, raw_diff);
		imageStore(out_specular_rad_dist, px, raw_spec);
		return;
	}

	uint rng = pt_hash_u32((idx ^ 0x9e3779b9u) + params.frame_index * 1664525u);
	vec3 view_n;
	float roughness;
	pt_unpack_normal_roughness(textureLod(sampler2D(normal_roughness_tex, nearest_sampler), uv, 0.0), view_n, roughness);
	mat3 inv_view3 = mat3(params.inv_view);
	vec3 cam_pos = params.inv_view[3].xyz;
	vec3 world_pos = pt_reconstruct_world_pos(uv, depth, inv_view3, cam_pos);
	vec3 world_normal = normalize(inv_view3 * view_n);

	PtRestirReservoir center = temporal_reservoirs[idx];
	float center_lum = (center.meta.z >= -0.5 && center.norm_phat.w > 1e-12 && center.pos_dist.w > 1e-3 && center.meta.w > 1e-3) ? pt_luminance(center.rad_m.rgb) : 0.0;
	bool center_valid = center_lum > 1e-12;
	PtRestirReservoir res;
	res.pos_dist = vec4(0.0);
	res.norm_phat = vec4(0.0, 1.0, 0.0, 0.0);
	res.rad_m = vec4(0.0);
	res.meta = vec4(0.0, 0.0, -1.0, 1.0);

	float m_c = max(center.rad_m.w, 1.0);
	float mc_center_phat = m_c * center.norm_phat.w;
	float m_cur = 1.0;
	bool winner_is_neighbor = false;
	const float inv_taps = 1.0 / float(SPATIAL_TAPS);

	float base_angle = pt_rand01(rng) * (2.0 * PI);
	vec2 tap_dir = vec2(cos(base_angle), sin(base_angle));
	float radius = max(params.spatial_radius, 4.0);
	float max_depth_diff = params.depth_threshold * max(depth, 1e-4);
	for (int i = 0; i < SPATIAL_TAPS; i++) {
		vec2 dir = tap_dir;
		tap_dir = vec2(-tap_dir.y, tap_dir.x);
		float r = radius * sqrt(pt_rand01(rng));
		ivec2 q_px = px + ivec2(round(dir * r));
		if (uint(q_px.x) >= params.width || uint(q_px.y) >= params.height) {
			continue;
		}
		vec2 q_uv = (vec2(q_px) + 0.5) * params.inv_size;
		float q_depth = textureLod(sampler2D(depth_tex, nearest_sampler), q_uv, 0.0).r;
		if (q_depth <= 1e-6 || q_depth >= 1.0 - 1e-6) {
			continue;
		}
		if (abs(q_depth - depth) >= max_depth_diff) {
			continue;
		}
		vec4 q_nr = textureLod(sampler2D(normal_roughness_tex, nearest_sampler), q_uv, 0.0);
		float q_rough = pt_unpack_roughness(q_nr.a);
		if (abs(q_rough - roughness) > 0.25) {
			continue;
		}
		vec3 q_vn = pt_unpack_normal(q_nr.xyz);
		if (dot(q_vn, view_n) <= params.normal_threshold) {
			continue;
		}

		uint q_idx = uint(q_px.y) * params.width + uint(q_px.x);
		vec4 q_rad_m = temporal_reservoirs[q_idx].rad_m;
		float m_q = min(q_rad_m.w, params.max_temporal_m);
		if (m_q <= 0.0) {
			continue;
		}
		res.rad_m.w += m_q;
		float q_lum = pt_luminance(q_rad_m.rgb);
		if (q_lum > 1e-12) {
			vec4 q_meta = temporal_reservoirs[q_idx].meta;
			if (q_meta.x > 0.0 && q_meta.z >= -0.5 && q_meta.w > 1e-3) {
				vec4 q_pos_dist = temporal_reservoirs[q_idx].pos_dist;
				if (q_pos_dist.w > 1e-3) {
					vec4 q_norm_phat = temporal_reservoirs[q_idx].norm_phat;
					if (q_norm_phat.w > 0.0) {
						vec3 w_p;
						float d_p;
						float cos_2p;
						float jacobian = pt_reconnection_jacobian(world_pos, q_pos_dist.xyz, q_norm_phat.xyz, q_pos_dist.w, q_meta.w, w_p, d_p, cos_2p);
						if (d_p >= 0.35 && jacobian > 0.0) {
							float p_hat_p = pt_eval_target_lum(q_lum, world_normal, w_p, q_meta.z, roughness);
							float p_neigh_at_p = p_hat_p * jacobian;
							if (p_neigh_at_p > 0.0) {
								float mq_phat = m_q * q_norm_phat.w;
								float mis_neigh = inv_taps * mq_phat / max(mq_phat + m_c * p_neigh_at_p, 1e-12);
								float neigh_w = mis_neigh * p_neigh_at_p * q_meta.x;
								res.meta.y += neigh_w;
								if (neigh_w > 0.0 && pt_rand01(rng) * res.meta.y < neigh_w) {
									res.pos_dist = vec4(q_pos_dist.xyz, d_p);
									res.norm_phat = vec4(q_norm_phat.xyz, p_hat_p);
									res.rad_m.rgb = q_rad_m.rgb;
									res.meta.z = q_meta.z;
									res.meta.w = cos_2p;
									winner_is_neighbor = true;
								}
							}
						}
					}
				}
			}
		}

		if (center_valid) {
			vec3 q_pos = pt_reconstruct_world_pos(q_uv, q_depth, inv_view3, cam_pos);
			vec3 w_q;
			float d_q;
			float cos_2q;
			float j_pq = pt_reconnection_jacobian(q_pos, center.pos_dist.xyz, center.norm_phat.xyz, center.pos_dist.w, center.meta.w, w_q, d_q, cos_2q);
			if (j_pq > 0.0) {
				vec3 q_wn_raw = inv_view3 * q_vn;
				if (dot(q_wn_raw, w_q) > 0.0) {
					vec3 q_wn = normalize(q_wn_raw);
					float p_center_at_q = pt_eval_target_lum(center_lum, q_wn, w_q, center.meta.z, q_rough) * j_pq;
					if (p_center_at_q > 0.0) {
						float mq_pcenter = m_q * p_center_at_q;
						m_cur -= inv_taps * mq_pcenter / max(mq_pcenter + mc_center_phat, 1e-12);
					}
				}
			}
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
		vec3 anchor_off = ray_scene.camera_to_anchor - cam_pos;
		vec3 orig_a = world_pos + anchor_off + world_normal * 0.02;
		vec3 dst_a = res.pos_dist.xyz + anchor_off;
		vec3 delta_a = dst_a - orig_a;
		float d_len2 = dot(delta_a, delta_a);
		if (d_len2 > 0.0036 && ray_scene_finite(orig_a) && ray_scene_finite(delta_a)) {
			float inv_d = inversesqrt(d_len2);
			float d_len = d_len2 * inv_d;
			RaySceneHit vis_hit;
			if (ray_scene_trace_masked_near(orig_a, delta_a * inv_d, max(d_len - 0.04, 1e-4), true, false, 0u, RAY_SCENE_ALL_CASTERS, rng, 0.0, vis_hit)) {
				res = center;
				res.rad_m.w = min(res.rad_m.w, params.max_spatial_m);
			}
		}
	}
#endif

	out_reservoirs[idx] = res;

	bool has_res = (res.meta.x > 0.0 && res.meta.z >= -0.5);
	bool is_spec = res.meta.z > 0.5;
	bool add_raw_diff = (center.meta.y < -0.5 || (params.has_initial_reservoirs & 2u) != 0u);
	vec4 raw_diff = (is_spec || add_raw_diff || !has_res) ? textureLod(sampler2D(in_diffuse_rad_dist, nearest_sampler), uv, 0.0) : vec4(0.0);

	vec3 resolved = vec3(0.0);
	float out_dist = raw_diff.a;
	if (has_res) {
		float brdf_norm = 1.0;
		if (!is_spec) {
			vec3 w_out = res.pos_dist.xyz - world_pos;
			float w_len2 = dot(w_out, w_out);
			float cos_out = w_len2 > 1e-8 ? max(dot(world_normal, w_out * inversesqrt(w_len2)), 0.0) : 0.0;
			brdf_norm = cos_out * (1.0 / PI);
		}
		resolved = max(res.rad_m.rgb * (res.meta.x * brdf_norm), vec3(0.0));
		out_dist = res.pos_dist.w;
	}
	if (add_raw_diff) {
		resolved += max(raw_diff.rgb, vec3(0.0));
	}
	uvec3 res_bits = floatBitsToUint(resolved) & 0x7fffffffu;
	if (max(res_bits.x, max(res_bits.y, res_bits.z)) >= 0x7f800000u) {
		resolved = vec3(0.0);
	}
	vec4 out_diff = is_spec ? raw_diff : vec4(resolved, out_dist);
	vec4 out_spec = is_spec ? vec4(resolved, out_dist) : textureLod(sampler2D(in_specular_rad_dist, nearest_sampler), uv, 0.0);
	imageStore(out_diffuse_rad_dist, px, out_diff);
	imageStore(out_specular_rad_dist, px, out_spec);
}
