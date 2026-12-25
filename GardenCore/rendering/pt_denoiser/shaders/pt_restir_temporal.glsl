#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

struct PtRestirReservoir {
	vec4 pos_dist;
	vec4 norm_phat;
	vec4 rad_m;
	vec4 meta;
};

layout(set = 0, binding = 0) uniform texture2D depth_tex;
layout(set = 0, binding = 1) uniform texture2D normal_roughness_tex;
layout(set = 0, binding = 2) uniform texture2D prev_depth_tex;
layout(set = 0, binding = 3) uniform texture2D prev_normal_roughness_tex;
layout(set = 0, binding = 4) uniform texture2D in_diffuse_rad_dist;
layout(set = 0, binding = 5) uniform texture2D in_specular_rad_dist;
layout(set = 0, binding = 6) uniform sampler nearest_sampler;

layout(set = 0, binding = 7, std430) readonly buffer InitialReservoirBuffer {
	PtRestirReservoir initial_reservoirs[];
};

layout(set = 0, binding = 8, std430) readonly buffer PrevReservoirBuffer {
	PtRestirReservoir prev_reservoirs[];
};

layout(set = 0, binding = 9, std430) writeonly buffer OutTemporalReservoirBuffer {
	PtRestirReservoir out_reservoirs[];
};

layout(set = 0, binding = 10, std140) uniform PtRestirParams {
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

const float PI = 3.14159265359;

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

PtRestirReservoir pt_empty_reservoir() {
	PtRestirReservoir r;
	r.pos_dist = vec4(0.0);
	r.norm_phat = vec4(0.0, 1.0, 0.0, 0.0);
	r.rad_m = vec4(0.0);
	r.meta = vec4(0.0, 0.0, 0.0, 1.0);
	return r;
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

PtRestirReservoir pt_init_from_textures(vec2 uv, vec3 world_pos, vec3 world_normal, float roughness, inout uint rng) {
	vec4 diff_rd = textureLod(sampler2D(in_diffuse_rad_dist, nearest_sampler), uv, 0.0);
	vec4 spec_rd = textureLod(sampler2D(in_specular_rad_dist, nearest_sampler), uv, 0.0);
	vec3 diff_c = any(isnan(diff_rd.rgb)) || any(isinf(diff_rd.rgb)) ? vec3(0.0) : max(diff_rd.rgb, vec3(0.0));
	vec3 spec_c = any(isnan(spec_rd.rgb)) || any(isinf(spec_rd.rgb)) ? vec3(0.0) : max(spec_rd.rgb, vec3(0.0));

	float lum_d = pt_luminance(diff_c);
	float lum_s = pt_luminance(spec_c);
	float total_lum = lum_d + lum_s;
	if (total_lum <= 1e-12) {
		return pt_empty_reservoir();
	}

	bool pick_spec = (lum_s > 1e-12) && (pt_rand01(rng) * total_lum < lum_s);
	float lobe_type = pick_spec ? 1.0 : 0.0;
	vec3 rad = pick_spec ? spec_c : diff_c;
	float dist = max(pick_spec ? spec_rd.a : diff_rd.a, 0.25);
	vec3 x2 = world_pos + world_normal * dist;
	vec3 n2 = -world_normal;
	float p_hat = pt_eval_target(rad, world_normal, world_normal, lobe_type, roughness);

	PtRestirReservoir r;
	r.pos_dist = vec4(x2, dist);
	r.norm_phat = vec4(n2, p_hat);
	r.rad_m = vec4(rad, 1.0);
	r.meta = vec4(p_hat > 1e-12 ? 1.0 : 0.0, p_hat, lobe_type, 1.0);
	return r;
}

void pt_combine_reservoir(inout PtRestirReservoir dst, PtRestirReservoir cand, float cand_weight, float new_phat, float new_dist, float new_cos2, inout uint rng) {
	dst.meta.y += cand_weight;
	dst.rad_m.w += cand.rad_m.w;
	if (cand_weight > 0.0 && pt_rand01(rng) * dst.meta.y < cand_weight) {
		dst.pos_dist = vec4(cand.pos_dist.xyz, new_dist);
		dst.norm_phat = vec4(cand.norm_phat.xyz, new_phat);
		dst.rad_m.rgb = cand.rad_m.rgb;
		dst.meta.z = cand.meta.z;
		dst.meta.w = new_cos2;
	}
}

void main() {
	uvec2 gid = gl_GlobalInvocationID.xy;
	if (gid.x >= params.width || gid.y >= params.height) {
		return;
	}
	uint idx = gid.y * params.width + gid.x;
	vec2 uv = (vec2(gid) + 0.5) * params.inv_size;

	float depth = textureLod(sampler2D(depth_tex, nearest_sampler), uv, 0.0).r;
	if (depth <= 1e-6 || depth >= 1.0 - 1e-6) {
		out_reservoirs[idx] = pt_empty_reservoir();
		return;
	}

	uint rng = pt_hash_u32(idx ^ (params.frame_index * 747796405u + 2891336453u));
	vec3 view_n;
	float roughness;
	pt_unpack_normal_roughness(textureLod(sampler2D(normal_roughness_tex, nearest_sampler), uv, 0.0), view_n, roughness);
	vec3 world_pos = pt_reconstruct_world_pos(uv, depth);
	vec3 world_normal = normalize(mat3(params.inv_view) * view_n);

	PtRestirReservoir cur = (params.has_initial_reservoirs != 0u)
			? initial_reservoirs[idx]
			: pt_init_from_textures(uv, world_pos, world_normal, roughness, rng);

	PtRestirReservoir res = pt_empty_reservoir();
	float m_c = max(cur.rad_m.w, 1.0);
	float m_cur = 1.0;

	if (params.has_history != 0u) {
		vec4 prev_clip = params.prev_view_proj * vec4(world_pos, 1.0);
		if (prev_clip.w > 1e-5) {
			vec2 prev_uv = (prev_clip.xy / prev_clip.w) * 0.5 + 0.5;
			if (all(greaterThanEqual(prev_uv, vec2(0.0))) && all(lessThan(prev_uv, vec2(1.0)))) {
				ivec2 prev_px = clamp(ivec2(prev_uv * vec2(params.width, params.height)), ivec2(0), ivec2(int(params.width) - 1, int(params.height) - 1));
				float prev_depth = textureLod(sampler2D(prev_depth_tex, nearest_sampler), prev_uv, 0.0).r;
				vec3 prev_vn;
				float prev_rough;
				pt_unpack_normal_roughness(textureLod(sampler2D(prev_normal_roughness_tex, nearest_sampler), prev_uv, 0.0), prev_vn, prev_rough);
				float depth_diff = abs(prev_depth - depth) / max(depth, 1e-4);
				if (prev_depth > 1e-6 && depth_diff < params.depth_threshold && dot(prev_vn, view_n) > params.normal_threshold) {
					uint prev_idx = uint(prev_px.y) * params.width + uint(prev_px.x);
					PtRestirReservoir hist = prev_reservoirs[prev_idx];
					float m_q = min(hist.rad_m.w, params.max_temporal_m);
					hist.rad_m.w = m_q;
					if (m_q > 0.0) {
						if (hist.meta.x > 0.0 && hist.pos_dist.w > 1e-4 && hist.meta.z >= -0.5) {
							vec3 w_p;
							float d_p;
							float cos_2p;
							float jacobian = pt_reconnection_jacobian(world_pos, hist.pos_dist.xyz, hist.norm_phat.xyz, hist.pos_dist.w, hist.meta.w, w_p, d_p, cos_2p);
							float p_hat_p = pt_eval_target(hist.rad_m.rgb, world_normal, w_p, hist.meta.z, roughness);
							float p_hist_at_p = p_hat_p * jacobian;
							float mis_hist = (m_q * hist.norm_phat.w) / max(m_q * hist.norm_phat.w + m_c * p_hist_at_p, 1e-12);
							float hist_w = mis_hist * p_hist_at_p * hist.meta.x;
							pt_combine_reservoir(res, hist, hist_w, p_hat_p, d_p, cos_2p, rng);
						} else {
							res.rad_m.w += m_q;
						}

						if (cur.meta.z >= -0.5 && cur.norm_phat.w > 1e-12 && cur.pos_dist.w > 1e-4) {
							vec3 w_q;
							float d_q;
							float cos_2q;
							float j_pq = pt_reconnection_jacobian(world_pos, cur.pos_dist.xyz, cur.norm_phat.xyz, cur.pos_dist.w, cur.meta.w, w_q, d_q, cos_2q);
							float p_cur_at_q = pt_eval_target(cur.rad_m.rgb, world_normal, w_q, cur.meta.z, prev_rough) * j_pq;
							m_cur -= (m_q * p_cur_at_q) / max(m_q * p_cur_at_q + m_c * cur.norm_phat.w, 1e-12);
						}
					}
				}
			}
		}
	}

	float cur_w = max(m_cur, 0.0) * max(cur.norm_phat.w * cur.meta.x, 0.0);
	pt_combine_reservoir(res, cur, cur_w, cur.norm_phat.w, cur.pos_dist.w, cur.meta.w, rng);

	res.meta.x = (res.norm_phat.w > 1e-12) ? min(res.meta.y / res.norm_phat.w, 64.0) : 0.0;
	res.meta.y = cur.meta.z;
	res.rad_m.w = min(res.rad_m.w, params.max_temporal_m + 1.0);
	out_reservoirs[idx] = res;
}
