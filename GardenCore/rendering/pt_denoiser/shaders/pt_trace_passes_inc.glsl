vec3 pt_trace_lobe_path(vec3 p_origin, vec3 p_dir, uint p_max_b, bool p_use_sharc, bool p_update_sharc, bool p_skip_b1_table_emit, inout uint r_rng, out float r_first_dist, out vec3 r_hit_pos, out vec3 r_hit_norm, out float r_hit_rough) {
	r_first_dist = PT_MISS_DISTANCE;
	r_hit_pos = vec3(0.0);
	r_hit_norm = vec3(0.0, 1.0, 0.0);
	r_hit_rough = 1.0;
	if (!ray_scene_finite(p_origin) || !ray_scene_finite(p_dir) || dot(p_dir, p_dir) < 0.5 || params.max_distance <= params.ray_bias * 2.0) {
		return vec3(0.0);
	}
	vec3 rad = vec3(0.0);
	vec3 throughput = vec3(1.0);
	vec3 ro = p_origin;
	vec3 rd = p_dir;
	float prev_pdf = 1.0;

	for (uint bounce = 1u; bounce <= p_max_b; bounce++) {
		RaySceneHit hit;
		if (!ray_scene_trace_masked_near(ro, rd, params.max_distance, false, false, 0u, RAY_SCENE_ALL_CASTERS, pt_rng_step(r_rng), bounce == 1u ? 0.25 : 0.0, hit)) {
			vec3 sky_l = pt_sample_sky(rd);
			rad += throughput * sky_l;
			break;
		}
		PT_SER_REORDER(hit.instance & 0xFFu, 8);
		RayScenePbrHit sh = ray_scene_shade_hit(hit, ro, rd);
		if (bounce >= 2u && p_use_sharc && !p_update_sharc) {
			uint sharc_lod = sharc_lod_level(sh.position, ray_scene.camera_to_anchor, ray_scene.sharc_voxel_size);
			float sharc_cell = ray_scene.sharc_voxel_size * float(1u << sharc_lod);
			if (hit.t > sharc_cell * 1.7320508) {
				vec3 sharc_rad;
				float sharc_samples;
				if (ray_scene_sharc_query(sh.position, sh.shading_normal, sharc_rad, sharc_samples) && sharc_samples >= 4.0) {
					rad += throughput * sharc_rad;
					break;
				}
			}
		}
		vec3 wo = -rd;
		if (bounce == 1u) {
			r_first_dist = hit.t;
			r_hit_pos = sh.position - ray_scene.camera_to_anchor + params.inv_view[3].xyz;
			r_hit_norm = sh.shading_normal;
			r_hit_rough = sh.roughness;
		}

		vec3 emit_l = vec3(0.0);
		vec3 local_rad = vec3(0.0);
		if (any(notEqual(sh.emission, vec3(0.0)))) {
			emit_l = sh.emission * ray_scene.emissive_exposure_normalization;
			bool b1_in_table = (bounce == 1u && p_skip_b1_table_emit && ray_scene_triangle_emitter_count() > 0u && !ray_scene_triangle_emitters_capped() && (ray_scene_instances.data[hit.instance].pad & 4u) == 0u);
			float emit_mis = b1_in_table ? 0.0 : ((bounce <= 1u || prev_pdf <= 1e-6) ? 1.0 : pt_mis_weight(prev_pdf, 0.25));
			local_rad = emit_l * emit_mis;
		}

		vec3 direct_l = pt_eval_unified_nee(sh, wo, r_rng);
		local_rad += direct_l;
		rad += throughput * local_rad;
		if (p_update_sharc) {
			ray_scene_sharc_update(sh.position, sh.shading_normal, direct_l + emit_l);
		}
		if (bounce >= p_max_b) {
			break;
		}

		PtBsdfSample bs;
		if (!pt_bsdf_sample(sh, wo, pt_rng_vec3(r_rng), bs)) {
			break;
		}
		throughput *= bs.weight;
		float max_t = max(throughput.r, max(throughput.g, throughput.b));
		if (max_t < 0.95) {
			float p_surv = max(max_t, 0.15);
			if (pt_rng_float(r_rng) >= p_surv) {
				break;
			}
			throughput /= p_surv;
		}
		prev_pdf = bs.pdf;
		ro = pt_offset_ray_origin(sh.position, sh.geom_normal, bs.is_transmission);
		rd = bs.wi;
		if (!ray_scene_finite(ro) || !ray_scene_finite(rd) || dot(rd, rd) < 0.5) {
			break;
		}
	}
	return pt_sanitize_rad(rad);
}

vec3 pt_trace_specular_path(vec3 p_origin, vec3 p_dir, uint p_max_b, bool p_use_sharc, inout uint r_rng, out float r_first_dist) {
	r_first_dist = PT_MISS_DISTANCE;
	if (!ray_scene_finite(p_origin) || !ray_scene_finite(p_dir) || dot(p_dir, p_dir) < 0.5 || params.max_distance <= params.ray_bias * 2.0) {
		return vec3(0.0);
	}
	vec3 rad = vec3(0.0);
	vec3 throughput = vec3(1.0);
	vec3 ro = p_origin;
	vec3 rd = p_dir;
	float prev_pdf = 1.0;

	for (uint bounce = 1u; bounce <= p_max_b; bounce++) {
		RaySceneHit hit;
		if (!ray_scene_trace_masked_near(ro, rd, params.max_distance, false, false, 0u, RAY_SCENE_ALL_CASTERS, pt_rng_step(r_rng), bounce == 1u ? 0.25 : 0.0, hit)) {
			rad += throughput * pt_sample_sky(rd);
			break;
		}
		PT_SER_REORDER(hit.instance & 0xFFu, 8);
		RayScenePbrHit sh = ray_scene_shade_hit(hit, ro, rd);
		if (bounce >= 2u && p_use_sharc) {
			uint sharc_lod = sharc_lod_level(sh.position, ray_scene.camera_to_anchor, ray_scene.sharc_voxel_size);
			float sharc_cell = ray_scene.sharc_voxel_size * float(1u << sharc_lod);
			if (hit.t > sharc_cell * 1.7320508) {
				vec3 sharc_rad;
				float sharc_samples;
				if (ray_scene_sharc_query(sh.position, sh.shading_normal, sharc_rad, sharc_samples) && sharc_samples >= 4.0) {
					rad += throughput * sharc_rad;
					break;
				}
			}
		}
		vec3 wo = -rd;
		if (bounce == 1u) {
			r_first_dist = hit.t;
		}

		vec3 local_rad = vec3(0.0);
		if (any(notEqual(sh.emission, vec3(0.0)))) {
			vec3 emit_l = sh.emission * ray_scene.emissive_exposure_normalization;
			float emit_mis = (bounce <= 1u || prev_pdf <= 1e-6) ? 1.0 : pt_mis_weight(prev_pdf, 0.25);
			local_rad = emit_l * emit_mis;
		}

		local_rad += pt_eval_unified_nee(sh, wo, r_rng);
		rad += throughput * local_rad;
		if (bounce >= p_max_b) {
			break;
		}

		PtBsdfSample bs;
		if (!pt_bsdf_sample(sh, wo, pt_rng_vec3(r_rng), bs)) {
			break;
		}
		throughput *= bs.weight;
		float max_t = max(throughput.r, max(throughput.g, throughput.b));
		if (max_t < 0.95) {
			float p_surv = max(max_t, 0.15);
			if (pt_rng_float(r_rng) >= p_surv) {
				break;
			}
			throughput /= p_surv;
		}
		prev_pdf = bs.pdf;
		ro = pt_offset_ray_origin(sh.position, sh.geom_normal, bs.is_transmission);
		rd = bs.wi;
		if (!ray_scene_finite(ro) || !ray_scene_finite(rd) || dot(rd, rd) < 0.5) {
			break;
		}
	}
	return pt_sanitize_rad(rad);
}

float pt_fetch_clamped_depth(ivec2 p_px, ivec2 p_max_px, out vec2 r_uv) {
	ivec2 cl = clamp(p_px, ivec2(0), p_max_px);
	r_uv = (vec2(cl) + 0.5) * params.inv_size;
	return textureLod(sampler2D(depth_tex, nearest_sampler), r_uv, 0.0).r;
}

vec3 pt_unproject_uv_depth(vec2 p_uv, float p_depth, mat3 p_cam_rot) {
	vec4 vh = params.inv_proj * vec4(p_uv * 2.0 - 1.0, p_depth, 1.0);
	return abs(vh.w) > 1e-6 ? (p_cam_rot * (vh.xyz / vh.w)) : vec3(0.0);
}

vec3 pt_reconstruct_geom_normal(ivec2 p_px, float p_depth, vec3 p_cam_rel, mat3 p_cam_rot, vec3 p_world_n, vec3 p_wo) {
	ivec2 max_px = ivec2(int(params.width) - 1, int(params.height) - 1);
	vec2 uv_l, uv_r, uv_u, uv_d;
	float d_l = pt_fetch_clamped_depth(p_px + ivec2(-1, 0), max_px, uv_l);
	float d_r = pt_fetch_clamped_depth(p_px + ivec2(1, 0), max_px, uv_r);
	float d_u = pt_fetch_clamped_depth(p_px + ivec2(0, -1), max_px, uv_u);
	float d_d = pt_fetch_clamped_depth(p_px + ivec2(0, 1), max_px, uv_d);
	bool use_r = abs(d_r - p_depth) < abs(d_l - p_depth);
	bool use_d = abs(d_d - p_depth) < abs(d_u - p_depth);
	vec3 dx = use_r ? (pt_unproject_uv_depth(uv_r, d_r, p_cam_rot) - p_cam_rel) : (p_cam_rel - pt_unproject_uv_depth(uv_l, d_l, p_cam_rot));
	vec3 dy = use_d ? (pt_unproject_uv_depth(uv_d, d_d, p_cam_rot) - p_cam_rel) : (p_cam_rel - pt_unproject_uv_depth(uv_u, d_u, p_cam_rot));
	vec3 gn = cross(dx, dy);
	float gl2 = dot(gn, gn);
	if (gl2 <= 1e-12) {
		return p_world_n;
	}
	gn *= inversesqrt(gl2);
	if (dot(gn, p_wo) < 0.0) {
		gn = -gn;
	}
	return dot(gn, p_world_n) >= 0.25 ? gn : p_world_n;
}

void pt_trace_pixel(ivec2 p_px, vec2 p_uv, uint p_pixel_idx) {
	float depth = textureLod(sampler2D(depth_tex, nearest_sampler), p_uv, 0.0).r;
	if (depth <= 1e-6 || depth >= 1.0 - 1e-6) {
		imageStore(out_diffuse_rad_dist, p_px, vec4(0.0, 0.0, 0.0, PT_MISS_DISTANCE));
		imageStore(out_specular_rad_dist, p_px, vec4(0.0, 0.0, 0.0, PT_MISS_DISTANCE));
		pt_store_empty_reservoir(p_pixel_idx);
		return;
	}

	vec4 view_h = params.inv_proj * vec4(p_uv * 2.0 - 1.0, depth, 1.0);
	if (abs(view_h.w) < 1e-6) {
		imageStore(out_diffuse_rad_dist, p_px, vec4(0.0, 0.0, 0.0, PT_MISS_DISTANCE));
		imageStore(out_specular_rad_dist, p_px, vec4(0.0, 0.0, 0.0, PT_MISS_DISTANCE));
		pt_store_empty_reservoir(p_pixel_idx);
		return;
	}
	vec3 view_pos = view_h.xyz / view_h.w;
	mat3 cam_rot = mat3(params.inv_view);
	vec3 cam_rel = cam_rot * view_pos;
	float cam_len2 = dot(cam_rel, cam_rel);
	if (cam_len2 < 1e-8 || !ray_scene_finite(cam_rel)) {
		imageStore(out_diffuse_rad_dist, p_px, vec4(0.0, 0.0, 0.0, PT_MISS_DISTANCE));
		imageStore(out_specular_rad_dist, p_px, vec4(0.0, 0.0, 0.0, PT_MISS_DISTANCE));
		pt_store_empty_reservoir(p_pixel_idx);
		return;
	}
	float inv_cam_len = inversesqrt(cam_len2);
	float cam_len = cam_len2 * inv_cam_len;
	vec3 ray_pos = cam_rel + ray_scene.camera_to_anchor;
	vec3 wo = -cam_rel * inv_cam_len;

	vec4 nr = textureLod(sampler2D(normal_roughness_tex, nearest_sampler), p_uv, 0.0);
	vec3 view_n = nr.xyz * 2.0 - 1.0;
	vec3 world_n = dot(view_n, view_n) > 1e-8 ? normalize(cam_rot * view_n) : wo;
	float wo_ndw = dot(world_n, wo);
	if (wo_ndw < 0.0) {
		world_n = -world_n;
		wo_ndw = -wo_ndw;
	}
	float rough0 = pt_decode_roughness(nr.a);
	vec3 albedo0;
	vec3 f0_0;
	float fog_t0;
	float backlight_raw;
	pt_load_primary_albedo_f0_alpha(p_px, p_uv, rough0, albedo0, f0_0, fog_t0, backlight_raw);
	float metallic0 = clamp((max(f0_0.r, max(f0_0.g, f0_0.b)) - 0.04) / 0.96, 0.0, 1.0);
	RayScenePbrHit sh = ray_scene_make_pbr_hit(ray_pos, world_n, world_n, albedo0, metallic0, rough0, 0.0, 0.05, 1.5, 0.0);

	uint rng = ray_scene_hash(uint(p_px.x) * 1973u ^ uint(p_px.y) * 9277u ^ (params.frame_index + 1u) * 26699u);
	bool use_sharc = (params.flags & PT_FLAG_SHARC) != 0u;
	bool update_sharc = use_sharc && (((p_px.x ^ int(params.frame_index)) & 3) == 0) && (((p_px.y ^ int(params.frame_index >> 2u)) & 3) == 0);
	uint max_b = clamp(params.max_bounces, 1u, 3u);
	vec3 ray_origin = pt_offset_ray_origin(ray_pos, world_n, false);

	bool unified_direct = (params.flags & PT_FLAG_UNIFIED_DIRECT) != 0u;
	float backlight0 = unified_direct ? backlight_raw : 0.0;
	bool diff_transmitted = false;
	vec3 diff_n = world_n;
	vec3 diff_origin = ray_origin;
	float diff_lobe_scale = 1.0;
	if (backlight0 > 1e-4) {
		float p_trans = backlight0 / (1.0 + backlight0);
		diff_lobe_scale = 1.0 + backlight0;
		if (pt_rng_float(rng) < p_trans) {
			diff_transmitted = true;
			diff_n = -world_n;
			diff_origin = ray_pos - world_n * max(params.ray_bias * 4.0, 0.08);
		}
	}
	vec3 diff_t;
	vec3 diff_b;
	pt_build_onb(diff_n, diff_t, diff_b);
	vec3 diff_local = pt_sample_cosine_hemisphere(vec2(pt_rng_float(rng), pt_rng_float(rng)));
	vec3 diff_dir = normalize(pt_to_world(diff_local, diff_t, diff_b, diff_n));

	float diff_dist;
	vec3 diff_hpos;
	vec3 diff_hnorm;
	float diff_hrough;
	vec3 diff_rad = pt_trace_lobe_path(diff_origin, diff_dir, max_b, use_sharc, update_sharc, unified_direct, rng, diff_dist, diff_hpos, diff_hnorm, diff_hrough) * diff_lobe_scale;

	vec3 spec_rad = vec3(0.0);
	float spec_dist = PT_MISS_DISTANCE;
	if ((rough0 < 0.85 || (unified_direct && metallic0 > 0.1)) && wo_ndw > 1e-4) {
		vec3 onb_t = diff_t;
		vec3 onb_b = diff_b;
		if (diff_transmitted) {
			pt_build_onb(world_n, onb_t, onb_b);
		}
		float alpha = max(rough0 * rough0, 0.002);
		vec3 wo_local = vec3(dot(wo, onb_t), dot(wo, onb_b), wo_ndw);
		vec3 h_local = pt_sample_ggx_vndf(wo_local, alpha, vec2(pt_rng_float(rng), pt_rng_float(rng)));
		vec3 spec_h = normalize(pt_to_world(h_local, onb_t, onb_b, world_n));
		vec3 spec_dir = reflect(-wo, spec_h);
		float spec_ndw = dot(spec_dir, world_n);
		if (spec_ndw <= 1e-4) {
			vec3 ms_local = pt_sample_cosine_hemisphere(vec2(pt_rng_float(rng), pt_rng_float(rng)));
			spec_dir = normalize(pt_to_world(ms_local, onb_t, onb_b, world_n));
			spec_ndw = dot(spec_dir, world_n);
		}
		if (spec_ndw > 1e-4) {
			uint spec_max_b = (rough0 >= 0.55 && metallic0 < 0.1) ? 1u : min(max_b, 2u);
			spec_rad = pt_trace_specular_path(ray_origin, spec_dir, spec_max_b, use_sharc, rng, spec_dist);
		}
	}

	vec3 dir_diff = vec3(0.0);
	vec3 dir_spec = vec3(0.0);
	if (unified_direct) {
		vec3 geom_n = pt_reconstruct_geom_normal(p_px, depth, cam_rel, cam_rot, world_n, wo);
		pt_eval_primary_direct(sh, wo, geom_n, cam_len, f0_0, backlight0, rng, dir_diff, dir_spec);
	}

	diff_rad = pt_sanitize_rad(diff_rad);
	spec_rad = pt_sanitize_rad(spec_rad);
	float diff_luma = dot(diff_rad, luminance_weights);
	bool need_diff_clamp = diff_luma > 16.0;
	bool need_spec_clamp = dot(spec_rad, luminance_weights) > 16.0;
	if (need_diff_clamp || need_spec_clamp) {
		float sky_ref = dot(pt_sample_sky(vec3(0.0, 1.0, 0.0)), luminance_weights);
		if (need_diff_clamp) {
			diff_rad = pt_clamp_firefly(diff_rad, max(16.0, sky_ref * 12.0));
			diff_luma = dot(diff_rad, luminance_weights);
		}
		if (need_spec_clamp) {
			spec_rad = pt_clamp_firefly(spec_rad, max(16.0, sky_ref * 16.0));
		}
	}
	bool use_restir = (params.flags & PT_FLAG_RESTIR) != 0u;
	bool can_reconnect = (!diff_transmitted) && (diff_hrough >= 0.25) && (diff_dist >= 0.35) && (diff_dist < PT_MISS_DISTANCE * 0.5);
	vec3 out_diff_rgb = (unified_direct && use_restir && can_reconnect) ? dir_diff : (diff_rad + dir_diff);
	imageStore(out_diffuse_rad_dist, p_px, vec4(out_diff_rgb, diff_dist));
	imageStore(out_specular_rad_dist, p_px, vec4(spec_rad + dir_spec, spec_dist));

	if (use_restir) {
		PtRestirReservoir res;
		res.pos_dist = vec4(diff_hpos, diff_dist);
		float phat = 0.0;
		float w = 0.0;
		if (can_reconnect) {
			float diff_cos = max(dot(world_n, diff_dir), 0.0);
			float diff_pdf = max(diff_cos * PT_INV_PI, 1e-4);
			phat = diff_luma * diff_pdf;
			w = phat > 1e-12 ? (1.0 / diff_pdf) : 0.0;
		}
		res.norm_phat = vec4(diff_hnorm, phat);
		res.rad_m = vec4(diff_rad, 1.0);
		res.meta = vec4(w, phat * w, can_reconnect ? 0.0 : -1.0, clamp(abs(dot(diff_hnorm, -diff_dir)), 0.0, 1.0));
		initial_reservoirs.data[p_pixel_idx] = res;
	}
}
#ifdef MODE_TRACE_DIRECT
void pt_trace_direct_pixel(ivec2 p_px, vec2 p_uv, uint p_pixel_idx) {
	float depth = textureLod(sampler2D(depth_tex, nearest_sampler), p_uv, 0.0).r;
	if (depth <= 1e-6 || depth >= 1.0 - 1e-6) {
		imageStore(out_diffuse_rad_dist, p_px, vec4(0.0, 0.0, 0.0, PT_MISS_DISTANCE));
		imageStore(out_specular_rad_dist, p_px, vec4(0.0, 0.0, 0.0, PT_MISS_DISTANCE));
		pt_store_empty_reservoir(p_pixel_idx);
		return;
	}
	vec4 view_h = params.inv_proj * vec4(p_uv * 2.0 - 1.0, depth, 1.0);
	if (abs(view_h.w) < 1e-6) {
		imageStore(out_diffuse_rad_dist, p_px, vec4(0.0, 0.0, 0.0, PT_MISS_DISTANCE));
		imageStore(out_specular_rad_dist, p_px, vec4(0.0, 0.0, 0.0, PT_MISS_DISTANCE));
		pt_store_empty_reservoir(p_pixel_idx);
		return;
	}
	vec3 view_pos = view_h.xyz / view_h.w;
	mat3 cam_rot = mat3(params.inv_view);
	vec3 cam_rel = cam_rot * view_pos;
	float cam_len2 = dot(cam_rel, cam_rel);
	if (cam_len2 < 1e-8 || !ray_scene_finite(cam_rel)) {
		imageStore(out_diffuse_rad_dist, p_px, vec4(0.0, 0.0, 0.0, PT_MISS_DISTANCE));
		imageStore(out_specular_rad_dist, p_px, vec4(0.0, 0.0, 0.0, PT_MISS_DISTANCE));
		pt_store_empty_reservoir(p_pixel_idx);
		return;
	}
	float inv_cam_len = inversesqrt(cam_len2);
	float cam_len = cam_len2 * inv_cam_len;
	vec3 ray_pos = cam_rel + ray_scene.camera_to_anchor;
	vec3 wo = -cam_rel * inv_cam_len;
	vec4 nr = textureLod(sampler2D(normal_roughness_tex, nearest_sampler), p_uv, 0.0);
	vec3 view_n = nr.xyz * 2.0 - 1.0;
	vec3 world_n = dot(view_n, view_n) > 1e-8 ? normalize(cam_rot * view_n) : wo;
	float wo_ndw = dot(world_n, wo);
	if (wo_ndw < 0.0) {
		world_n = -world_n;
		wo_ndw = -wo_ndw;
	}
	float rough0 = pt_decode_roughness(nr.a);
	vec3 albedo0;
	vec3 f0_0;
	float fog_t0;
	float backlight0;
	pt_load_primary_albedo_f0_alpha(p_px, p_uv, rough0, albedo0, f0_0, fog_t0, backlight0);
	float metallic0 = clamp((max(f0_0.r, max(f0_0.g, f0_0.b)) - 0.04) / 0.96, 0.0, 1.0);
	RayScenePbrHit sh = ray_scene_make_pbr_hit(ray_pos, world_n, world_n, albedo0, metallic0, rough0, 0.0, 0.05, 1.5, 0.0);
	uint rng = ray_scene_hash(uint(p_px.x) * 3571u ^ uint(p_px.y) * 7919u ^ (params.frame_index + 1u) * 26699u);
	vec3 geom_n = pt_reconstruct_geom_normal(p_px, depth, cam_rel, cam_rot, world_n, wo);
	vec3 dir_diff = vec3(0.0);
	vec3 dir_spec = vec3(0.0);
	pt_eval_primary_direct(sh, wo, geom_n, cam_len, f0_0, backlight0, rng, dir_diff, dir_spec);
	imageStore(out_diffuse_rad_dist, p_px, vec4(dir_diff, PT_MISS_DISTANCE));
	imageStore(out_specular_rad_dist, p_px, vec4(dir_spec, PT_MISS_DISTANCE));
}
#endif

#ifdef MODE_TRACE_DIFFUSE
void pt_trace_diffuse_pixel(ivec2 p_px, vec2 p_uv, uint p_pixel_idx) {
	float depth = textureLod(sampler2D(depth_tex, nearest_sampler), p_uv, 0.0).r;
	if (depth <= 1e-6 || depth >= 1.0 - 1e-6) {
		if ((params.flags & PT_FLAG_UNIFIED_DIRECT) == 0u) {
			imageStore(out_diffuse_rad_dist, p_px, vec4(0.0, 0.0, 0.0, PT_MISS_DISTANCE));
			pt_store_empty_reservoir(p_pixel_idx);
		}
		return;
	}
	vec4 view_h = params.inv_proj * vec4(p_uv * 2.0 - 1.0, depth, 1.0);
	if (abs(view_h.w) < 1e-6) {
		return;
	}
	vec3 view_pos = view_h.xyz / view_h.w;
	mat3 cam_rot = mat3(params.inv_view);
	vec3 cam_rel = cam_rot * view_pos;
	float cam_len2 = dot(cam_rel, cam_rel);
	if (cam_len2 < 1e-8 || !ray_scene_finite(cam_rel)) {
		return;
	}
	vec3 ray_pos = cam_rel + ray_scene.camera_to_anchor;
	vec3 wo = -cam_rel * inversesqrt(cam_len2);
	vec4 nr = textureLod(sampler2D(normal_roughness_tex, nearest_sampler), p_uv, 0.0);
	vec3 view_n = nr.xyz * 2.0 - 1.0;
	vec3 world_n = dot(view_n, view_n) > 1e-8 ? normalize(cam_rot * view_n) : wo;
	world_n = dot(world_n, wo) < 0.0 ? -world_n : world_n;
	uint rng = ray_scene_hash(uint(p_px.x) * 1973u ^ uint(p_px.y) * 9277u ^ (params.frame_index + 1u) * 26699u);
	bool use_sharc = (params.flags & PT_FLAG_SHARC) != 0u;
	bool update_sharc = use_sharc && (((p_px.x ^ int(params.frame_index)) & 3) == 0) && (((p_px.y ^ int(params.frame_index >> 2u)) & 3) == 0);
	uint max_b = clamp(params.max_bounces, 1u, 3u);
	vec3 ray_origin = pt_offset_ray_origin(ray_pos, world_n, false);
	bool unified_direct = (params.flags & PT_FLAG_UNIFIED_DIRECT) != 0u;
	float backlight0 = (unified_direct && (params.flags & PT_FLAG_HAS_PT_SIGNALS) != 0u) ? clamp(textureLod(sampler2D(specular_f0_rough_tex, nearest_sampler), p_uv, 0.0).a, 0.0, 1.0) : 0.0;
	bool diff_transmitted = false;
	vec3 diff_n = world_n;
	vec3 diff_origin = ray_origin;
	float diff_lobe_scale = 1.0;
	if (backlight0 > 1e-4) {
		float p_trans = backlight0 / (1.0 + backlight0);
		diff_lobe_scale = 1.0 + backlight0;
		if (pt_rng_float(rng) < p_trans) {
			diff_transmitted = true;
			diff_n = -world_n;
			diff_origin = ray_pos - world_n * max(params.ray_bias * 4.0, 0.08);
		}
	}
	vec3 diff_t;
	vec3 diff_b;
	pt_build_onb(diff_n, diff_t, diff_b);
	vec3 diff_local = pt_sample_cosine_hemisphere(vec2(pt_rng_float(rng), pt_rng_float(rng)));
	vec3 diff_dir = normalize(pt_to_world(diff_local, diff_t, diff_b, diff_n));
	float diff_dist;
	vec3 diff_hpos;
	vec3 diff_hnorm;
	float diff_hrough;
	vec3 diff_rad = pt_trace_lobe_path(diff_origin, diff_dir, max_b, use_sharc, update_sharc, unified_direct, rng, diff_dist, diff_hpos, diff_hnorm, diff_hrough) * diff_lobe_scale;
	diff_rad = pt_sanitize_rad(diff_rad);
	float diff_luma = dot(diff_rad, luminance_weights);
	if (diff_luma > 16.0) {
		float sky_ref = dot(pt_sample_sky(vec3(0.0, 1.0, 0.0)), luminance_weights);
		diff_rad = pt_clamp_firefly(diff_rad, max(16.0, sky_ref * 12.0));
		diff_luma = dot(diff_rad, luminance_weights);
	}
	vec3 dir_diff = unified_direct ? imageLoad(out_diffuse_rad_dist, p_px).rgb : vec3(0.0);
	bool use_restir = (params.flags & PT_FLAG_RESTIR) != 0u;
	bool can_reconnect = (!diff_transmitted) && (diff_hrough >= 0.25) && (diff_dist >= 0.35) && (diff_dist < PT_MISS_DISTANCE * 0.5);
	vec3 out_diff_rgb = (unified_direct && use_restir && can_reconnect) ? dir_diff : (diff_rad + dir_diff);
	imageStore(out_diffuse_rad_dist, p_px, vec4(out_diff_rgb, diff_dist));
	if (use_restir) {
		PtRestirReservoir res;
		res.pos_dist = vec4(diff_hpos, diff_dist);
		float phat = 0.0;
		float w = 0.0;
		if (can_reconnect) {
			float diff_cos = max(dot(world_n, diff_dir), 0.0);
			float diff_pdf = max(diff_cos * PT_INV_PI, 1e-4);
			phat = diff_luma * diff_pdf;
			w = phat > 1e-12 ? (1.0 / diff_pdf) : 0.0;
		}
		res.norm_phat = vec4(diff_hnorm, phat);
		res.rad_m = vec4(diff_rad, 1.0);
		res.meta = vec4(w, phat * w, can_reconnect ? 0.0 : -1.0, clamp(abs(dot(diff_hnorm, -diff_dir)), 0.0, 1.0));
		initial_reservoirs.data[p_pixel_idx] = res;
	}
}
#endif

#ifdef MODE_TRACE_SPECULAR
void pt_trace_specular_pixel(ivec2 p_px, vec2 p_uv) {
	float depth = textureLod(sampler2D(depth_tex, nearest_sampler), p_uv, 0.0).r;
	if (depth <= 1e-6 || depth >= 1.0 - 1e-6) {
		if ((params.flags & PT_FLAG_UNIFIED_DIRECT) == 0u) {
			imageStore(out_specular_rad_dist, p_px, vec4(0.0, 0.0, 0.0, PT_MISS_DISTANCE));
		}
		return;
	}
	vec4 nr = textureLod(sampler2D(normal_roughness_tex, nearest_sampler), p_uv, 0.0);
	float rough0 = pt_decode_roughness(nr.a);
	bool unified_direct = (params.flags & PT_FLAG_UNIFIED_DIRECT) != 0u;
	if (!unified_direct && rough0 >= 0.85) {
		imageStore(out_specular_rad_dist, p_px, vec4(0.0, 0.0, 0.0, PT_MISS_DISTANCE));
		return;
	}
	float f0_max = 0.0;
	if (rough0 >= 0.55) {
		vec3 f0_0 = pt_load_primary_f0_only(p_px, p_uv, rough0);
		f0_max = max(f0_0.r, max(f0_0.g, f0_0.b));
		float metallic0 = clamp((f0_max - 0.04) / 0.96, 0.0, 1.0);
		if (!(rough0 < 0.85 || (unified_direct && metallic0 > 0.1))) {
			if (!unified_direct) {
				imageStore(out_specular_rad_dist, p_px, vec4(0.0, 0.0, 0.0, PT_MISS_DISTANCE));
			}
			return;
		}
	}
	vec4 view_h = params.inv_proj * vec4(p_uv * 2.0 - 1.0, depth, 1.0);
	if (abs(view_h.w) < 1e-6) {
		return;
	}
	vec3 view_pos = view_h.xyz / view_h.w;
	mat3 cam_rot = mat3(params.inv_view);
	vec3 cam_rel = cam_rot * view_pos;
	float cam_len2 = dot(cam_rel, cam_rel);
	if (cam_len2 < 1e-8 || !ray_scene_finite(cam_rel)) {
		return;
	}
	vec3 ray_pos = cam_rel + ray_scene.camera_to_anchor;
	vec3 wo = -cam_rel * inversesqrt(cam_len2);
	vec3 view_n = nr.xyz * 2.0 - 1.0;
	vec3 world_n = dot(view_n, view_n) > 1e-8 ? normalize(cam_rot * view_n) : wo;
	float wo_ndw = dot(world_n, wo);
	if (wo_ndw < 0.0) {
		world_n = -world_n;
		wo_ndw = -wo_ndw;
	}
	vec3 spec_rad = vec3(0.0);
	float spec_dist = PT_MISS_DISTANCE;
	if (wo_ndw > 1e-4) {
		vec3 onb_t;
		vec3 onb_b;
		pt_build_onb(world_n, onb_t, onb_b);
		uint rng = ray_scene_hash(uint(p_px.x) * 5381u ^ uint(p_px.y) * 4099u ^ (params.frame_index + 1u) * 26699u);
		float alpha = max(rough0 * rough0, 0.002);
		vec3 wo_local = vec3(dot(wo, onb_t), dot(wo, onb_b), wo_ndw);
		vec3 h_local = pt_sample_ggx_vndf(wo_local, alpha, vec2(pt_rng_float(rng), pt_rng_float(rng)));
		vec3 spec_h = normalize(pt_to_world(h_local, onb_t, onb_b, world_n));
		vec3 spec_dir = reflect(-wo, spec_h);
		float spec_ndw = dot(spec_dir, world_n);
		if (spec_ndw <= 1e-4) {
			vec3 ms_local = pt_sample_cosine_hemisphere(vec2(pt_rng_float(rng), pt_rng_float(rng)));
			spec_dir = normalize(pt_to_world(ms_local, onb_t, onb_b, world_n));
			spec_ndw = dot(spec_dir, world_n);
		}
		if (spec_ndw > 1e-4) {
			bool use_sharc = (params.flags & PT_FLAG_SHARC) != 0u;
			uint max_b = clamp(params.max_bounces, 1u, 3u);
			uint spec_max_b = (rough0 >= 0.55 && f0_max <= 0.14) ? 1u : min(max_b, 2u);
			spec_rad = pt_trace_specular_path(pt_offset_ray_origin(ray_pos, world_n, false), spec_dir, spec_max_b, use_sharc, rng, spec_dist);
		}
	}
	spec_rad = pt_sanitize_rad(spec_rad);
	if (dot(spec_rad, luminance_weights) > 16.0) {
		float sky_ref = dot(pt_sample_sky(vec3(0.0, 1.0, 0.0)), luminance_weights);
		spec_rad = pt_clamp_firefly(spec_rad, max(16.0, sky_ref * 16.0));
	}
	vec3 dir_spec = unified_direct ? imageLoad(out_specular_rad_dist, p_px).rgb : vec3(0.0);
	imageStore(out_specular_rad_dist, p_px, vec4(spec_rad + dir_spec, spec_dist));
}
#endif
#endif

#ifdef MODE_COMPOSITE
void pt_composite_pixel(ivec2 p_px, vec2 p_uv) {
	float depth = textureLod(sampler2D(depth_tex, nearest_sampler), p_uv, 0.0).r;
	if (depth <= 1e-6 || depth >= 1.0 - 1e-6) {
		return;
	}
	vec3 diff_rad = pt_sanitize_rad(imageLoad(out_diffuse_rad_dist, p_px).rgb);
	vec3 spec_rad = pt_sanitize_rad(imageLoad(out_specular_rad_dist, p_px).rgb);
	bool has_diff = any(notEqual(diff_rad, vec3(0.0)));
	bool has_spec = any(notEqual(spec_rad, vec3(0.0)));
	vec4 orig = imageLoad(composite_color_img, p_px);
	if (!has_diff && !has_spec) {
		imageStore(composite_color_img, p_px, vec4(pt_sanitize_rad(orig.rgb), orig.a));
		return;
	}
	vec3 albedo0;
	vec3 f0_0;
	float fog_t;
	if ((params.flags & PT_FLAG_HAS_PT_SIGNALS) != 0u) {
		vec4 alb = textureLod(sampler2D(diffuse_albedo_tex, nearest_sampler), p_uv, 0.0);
		albedo0 = clamp(alb.rgb, vec3(0.03), vec3(1.0));
		fog_t = clamp(alb.a, 0.0, 1.0);
		f0_0 = has_spec ? clamp(textureLod(sampler2D(specular_f0_rough_tex, nearest_sampler), p_uv, 0.0).rgb, vec3(0.02), vec3(1.0)) : vec3(0.0);
	} else {
		float rough0 = pt_decode_roughness(textureLod(sampler2D(normal_roughness_tex, nearest_sampler), p_uv, 0.0).a);
		float backlight_unused;
		pt_load_primary_albedo_f0_alpha(p_px, p_uv, rough0, albedo0, f0_0, fog_t, backlight_unused);
	}
	vec3 final_rgb = pt_sanitize_rad(pt_sanitize_rad(orig.rgb) + (diff_rad * albedo0 + spec_rad * f0_0) * fog_t);
	imageStore(composite_color_img, p_px, vec4(final_rgb, orig.a));
}
#endif

