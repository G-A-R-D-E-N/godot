#if defined(MODE_SURFEL_TRACE) || defined(RAY_SCENE_SHADE_NEAR_ORIGIN)
vec3 ray_scene_shade_near_origin_bounce(vec3 p_position, vec3 p_normal, vec3 p_direction, float p_hit_t, vec3 p_origin_position, vec3 p_origin_normal, vec3 p_origin_view) {
	float spacing = ddgi.levels[0].spacing;
	float near_origin = (1.0 - smoothstep(spacing, spacing * 2.0, p_hit_t)) * (1.0 - smoothstep(spacing * 0.4, spacing, max(dot(p_position - p_origin_position, p_origin_normal), 0.0)));
	vec3 bounce = vec3(0.0);
	if (near_origin > 0.0) {
		bounce = near_origin * ddgi_sample_direction(p_origin_position - ray_scene.camera_to_anchor, p_origin_normal, p_origin_view, p_normal, 0.0, DDGI_NO_VIEW_LIMIT).rgb;
	}
	if (near_origin < 1.0) {
		bounce += (1.0 - near_origin) * ddgi_sample_direction(p_position - ray_scene.camera_to_anchor, p_normal, -p_direction, p_normal, 0.0, p_hit_t * 0.5).rgb;
	}
	return bounce;
}
#endif

vec4 shade_hit_surface_core(vec3 p_origin, vec3 p_direction, RaySceneHit hit, uint p_seed, uint p_material_index, RaySceneMaterial material, vec3 p_normal, vec3 p_position) {
	float bias = 0.01 + hit.t * 0.001;
	vec3 direct_irradiance = gi_hit_direct_light(p_position, p_normal, bias, RAY_SCENE_SHADE_MAX_DISTANCE, p_seed);
	vec3 bounce_irradiance = vec3(0.0);
	if (RAY_SCENE_SHADE_BOUNCE_ENERGY > 0.0) {
		vec3 bounce = vec3(0.0);
#ifdef MODE_SURFEL_TRACE
		SurfelLookup lookup = surfel_lookup(p_position, p_normal, SURFEL_INVALID);
		float surfel_weight = surfel_blend(lookup);
		if (surfel_weight < 1.0) {
			bounce = ray_scene_shade_near_origin_bounce(p_position, p_normal, p_direction, hit.t, origin_surfel_position, origin_surfel_normal, origin_surfel_normal);
			bounce = mix(bounce, surfel_eval_irradiance(lookup.sh_r, lookup.sh_g, lookup.sh_b, p_normal), surfel_weight);
		} else {
			bounce = surfel_eval_irradiance(lookup.sh_r, lookup.sh_g, lookup.sh_b, p_normal);
		}
#elif defined(RAY_SCENE_SHADE_NEAR_ORIGIN)
		bounce = ray_scene_shade_near_origin_bounce(p_position, p_normal, p_direction, hit.t, origin_receiver_position, origin_receiver_normal, origin_receiver_view);
#else
		bounce = ddgi_sample_direction(p_position - ray_scene.camera_to_anchor, p_normal, -p_direction, p_normal, 0.0, hit.t * 0.5).rgb;
#endif
		bounce_irradiance = bounce * RAY_SCENE_SHADE_BOUNCE_ENERGY;
	}
	vec3 surface_radiance = (ray_scene.pbr_secondary_hits != 0u)
			? ray_scene_eval_pbr_secondary(material, p_normal, -p_direction, direct_irradiance, bounce_irradiance)
			: material.albedo * (direct_irradiance + bounce_irradiance);
	vec3 radiance = ray_scene_hit_emission_from(hit, p_position, p_material_index, material) * RAY_SCENE_SHADE_EMISSION_EXPOSURE + surface_radiance;
	vec3 final_radiance = min(radiance, vec3(RAY_SCENE_SHADE_MAX_RADIANCE));
	if (ray_scene.sharc_capacity > 0u && ray_scene.pbr_secondary_hits == 0u) {
		ray_scene_sharc_update(p_position, p_normal, final_radiance);
	}
	return vec4(final_radiance, hit.t);
}

vec4 shade_hit_surface(vec3 p_origin, vec3 p_direction, RaySceneHit hit, uint p_seed, uint p_material_index, RaySceneMaterial material, vec3 p_hit_normal) {
	vec3 normal = hit.backface ? -p_hit_normal : p_hit_normal;
	vec3 position = p_origin + p_direction * hit.t;
#ifndef RAY_SCENE_REPLAY
	if (ray_scene.sharc_capacity > 0u && ray_scene.pbr_secondary_hits == 0u) {
		bool sharc_refresh = (((p_seed ^ (ray_scene.sharc_frame * 0x9e3779b9u)) & 3u) == 0u);
		if (!sharc_refresh) {
			vec3 sharc_rad;
			float sharc_samples;
			if (ray_scene_sharc_query(position, normal, sharc_rad, sharc_samples) && sharc_samples >= 4.0) {
				return vec4(min(sharc_rad, vec3(RAY_SCENE_SHADE_MAX_RADIANCE)), hit.t);
			}
		}
	}
#endif
	return shade_hit_surface_core(p_origin, p_direction, hit, p_seed, p_material_index, material, normal, position);
}

vec4 shade_hit_resolved(vec3 p_origin, vec3 p_direction, RaySceneHit hit, uint p_seed, uint p_material_index, RaySceneMaterial material, vec3 p_hit_normal) {
	bool two_sided = hit.blend || bool(material.flags & RAY_SCENE_MATERIAL_TWO_SIDED);
	if (hit.backface && !two_sided) {
		return vec4(0.0, 0.0, 0.0, -hit.t);
	}
	if (bool(material.flags & RAY_SCENE_MATERIAL_SKY_PORTAL)) {
#ifdef RAY_SCENE_PORTAL_SKY
		vec3 portal_radiance = material.emission * RAY_SCENE_SHADE_EMISSION_EXPOSURE + material.albedo * RAY_SCENE_PORTAL_SKY(p_direction);
#else
		vec3 portal_radiance = material.emission * RAY_SCENE_SHADE_EMISSION_EXPOSURE;
#endif
		return vec4(min(portal_radiance, vec3(RAY_SCENE_SHADE_MAX_RADIANCE)), hit.t);
	}
	return shade_hit_surface(p_origin, p_direction, hit, p_seed, p_material_index, material, p_hit_normal);
}

vec4 shade_hit(vec3 p_origin, vec3 p_direction, RaySceneHit hit, uint p_seed) {
	uint material_index = ray_scene_instances.data[hit.instance].material_offset + ray_scene_triangles.data[hit.triangle].surface;
	uint mat_flags = ray_scene_materials.data[material_index].flags;
	bool two_sided = hit.blend || bool(mat_flags & RAY_SCENE_MATERIAL_TWO_SIDED);
	if (hit.backface && !two_sided) {
		return vec4(0.0, 0.0, 0.0, -hit.t);
	}
	if (bool(mat_flags & RAY_SCENE_MATERIAL_SKY_PORTAL)) {
		vec3 portal_emission = ray_scene_materials.data[material_index].emission;
#ifdef RAY_SCENE_PORTAL_SKY
		vec3 portal_radiance = portal_emission * RAY_SCENE_SHADE_EMISSION_EXPOSURE + ray_scene_materials.data[material_index].albedo * RAY_SCENE_PORTAL_SKY(p_direction);
#else
		vec3 portal_radiance = portal_emission * RAY_SCENE_SHADE_EMISSION_EXPOSURE;
#endif
		return vec4(min(portal_radiance, vec3(RAY_SCENE_SHADE_MAX_RADIANCE)), hit.t);
	}
	vec3 hit_normal = ray_scene_hit_normal(hit);
	vec3 normal = hit.backface ? -hit_normal : hit_normal;
	vec3 position = p_origin + p_direction * hit.t;
#ifndef RAY_SCENE_REPLAY
	if (ray_scene.sharc_capacity > 0u && ray_scene.pbr_secondary_hits == 0u) {
		bool sharc_refresh = (((p_seed ^ (ray_scene.sharc_frame * 0x9e3779b9u)) & 3u) == 0u);
		if (!sharc_refresh) {
			vec3 sharc_rad;
			float sharc_samples;
			if (ray_scene_sharc_query(position, normal, sharc_rad, sharc_samples) && sharc_samples >= 4.0) {
				return vec4(min(sharc_rad, vec3(RAY_SCENE_SHADE_MAX_RADIANCE)), hit.t);
			}
		}
	}
#endif
	RaySceneMaterial material = ray_scene_materials.data[material_index];
	return shade_hit_surface_core(p_origin, p_direction, hit, p_seed, material_index, material, normal, position);
}
