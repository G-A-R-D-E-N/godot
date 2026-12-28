#define RAY_SCENE_HW_GROUP_COUNT 7u
#define RAY_SCENE_HW_BLEND_INSTANCES 8u
#define RAY_SCENE_HW_ALL_GROUPS 0x80u
#define RAY_SCENE_HW_REMAP_SHIFT 3u
#define RAY_SCENE_HW_POSED 4u
#define RAY_SCENE_HW_SINGLE_PASS 2u

uint ray_scene_hw_triangle_from(uint p_instance, uint p_pad, uint p_geometry, uint p_primitive) {
	uint blas_root = ray_scene_instances.data[p_instance].blas_root;
	uint region = p_pad >> RAY_SCENE_HW_REMAP_SHIFT;
	if (region == 0u) {
		return blas_root + p_primitive;
	}
	uint base = region - 1u;
	uint position = p_geometry == 0u ? p_primitive : ray_scene_hw_remap.data[base] + p_primitive;
	return blas_root + ray_scene_hw_remap.data[base + 1u + position];
}

uint ray_scene_hw_triangle(uint p_instance, uint p_geometry, uint p_primitive) {
	return ray_scene_hw_triangle_from(p_instance, ray_scene_instances.data[p_instance].pad, p_geometry, p_primitive);
}

uint ray_scene_hw_material(uint p_instance, uint p_triangle) {
	return ray_scene_instances.data[p_instance].material_offset + ray_scene_triangles.data[p_triangle].surface;
}

bool ray_scene_hw_blend(uint p_instance, uint p_triangle) {
	return (ray_scene_materials.data[ray_scene_hw_material(p_instance, p_triangle)].flags & RAY_SCENE_MATERIAL_BLEND) != 0u;
}

uint ray_scene_hw_cull_mask(uint p_caster_mask) {
	if (p_caster_mask == RAY_SCENE_ALL_CASTERS) {
		return 0xFFu;
	}
	uint count = ray_scene_hw_remap.data[RAY_SCENE_HW_GROUP_COUNT];
	for (uint g = 0u; g < count; g++) {
		if (ray_scene_hw_remap.data[g] == p_caster_mask) {
			return 1u << g;
		}
	}
	return RAY_SCENE_HW_ALL_GROUPS;
}

bool ray_scene_trace_masked_near(vec3 p_origin, vec3 p_direction, float p_t_max, bool p_any, bool p_shadow, uint p_skip, uint p_caster_mask, uint p_seed, float p_near_backface, out RaySceneHit r_hit) {
	r_hit.t = p_t_max;
	r_hit.instance = RAY_SCENE_NO_HIT;
	r_hit.triangle = 0u;
	r_hit.backface = false;
	r_hit.blend = false;
#ifdef RAY_SCENE_POSITION_FETCH
	r_hit.posed_normal = vec3(0.0);
	r_hit.posed_bary = vec2(0.0);
#endif
	if (ray_scene.instance_count == 0u || !(p_t_max >= 0.0) || !ray_scene_finite(p_origin) || !ray_scene_finite(p_direction) || p_direction == vec3(0.0)) {
		return false;
	}

	uint seed = RAY_SCENE_COVERAGE_SEED(p_seed);
	uint skip_mask = RAY_SCENE_SKIP_MASK(p_shadow, p_skip);
	uint cull_mask = ray_scene_hw_cull_mask(p_caster_mask);
	bool exact = cull_mask != RAY_SCENE_HW_ALL_GROUPS;
	uint ray_flags = (p_any ? gl_RayFlagsTerminateOnFirstHitEXT : gl_RayFlagsNoneEXT) | (exact ? gl_RayFlagsNoneEXT : gl_RayFlagsNoOpaqueEXT);
#ifdef RAY_SCENE_EXCLUDE
	if (exclude_count != 0u) {
		ray_flags |= gl_RayFlagsNoOpaqueEXT;
	}
#endif

	bool has_blend_instances = ray_scene_hw_remap.data[RAY_SCENE_HW_BLEND_INSTANCES] != 0u;
	float tie_scale = (!p_any && has_blend_instances) ? RAY_SCENE_TIE_SCALE(p_origin) : 0.0;
	float near_backface = clamp(p_near_backface, 0.0, p_t_max);
	rayQueryEXT query;
	uint pass = near_backface > 0.0 ? (p_any ? RAY_SCENE_HW_SINGLE_PASS : 0u) : 1u;
	uint committed_blend_inst = RAY_SCENE_NO_HIT;
	uint committed_blend_geom = 0u;
	uint committed_blend_prim = 0u;
	float committed_blend_t = -1.0;
	bool committed = false;
	while (true) {
		bool near_pass = pass == 0u;
		bool single_pass = pass == RAY_SCENE_HW_SINGLE_PASS;
		if (pass == 1u && near_backface > 0.0 && near_backface >= p_t_max) {
			break;
		}
		committed_blend_inst = RAY_SCENE_NO_HIT;
		committed_blend_geom = 0u;
		committed_blend_prim = 0u;
		committed_blend_t = -1.0;
		rayQueryInitializeEXT(query, ray_scene_tlas, near_pass ? ray_flags | gl_RayFlagsNoOpaqueEXT : ray_flags, cull_mask, p_origin, pass == 1u ? near_backface : 0.0, p_direction, near_pass ? near_backface : p_t_max);
		while (rayQueryProceedEXT(query)) {
			float cand_t = rayQueryGetIntersectionTEXT(query, false);
			if (!p_any && !has_blend_instances && rayQueryGetIntersectionTypeEXT(query, true) != gl_RayQueryCommittedIntersectionNoneEXT && cand_t >= rayQueryGetIntersectionTEXT(query, true)) {
				continue;
			}
			uint index = uint(rayQueryGetIntersectionInstanceCustomIndexEXT(query, false));
			if (!exact && RAY_SCENE_CASTER_SKIPS(ray_scene_instances.data[index].layer_mask, p_caster_mask)) {
				continue;
			}
			uint inst_pad = ray_scene_instances.data[index].pad;
#ifdef RAY_SCENE_STATIC_ONLY
			if ((inst_pad & RAY_SCENE_HW_POSED) != 0u) {
				continue;
			}
#endif
			uint geom = uint(rayQueryGetIntersectionGeometryIndexEXT(query, false));
			uint prim = uint(rayQueryGetIntersectionPrimitiveIndexEXT(query, false));
			uint triangle = ray_scene_hw_triangle_from(index, inst_pad, geom, prim);
			uint mat_idx = ray_scene_hw_material(index, triangle);
#ifdef RAY_SCENE_EXCLUDE
			if (exclude_count != 0u && ray_scene_excluded(mat_idx)) {
				continue;
			}
#endif
			uint flags = ray_scene_materials.data[mat_idx].flags;
			if ((flags & skip_mask) != 0u) {
				continue;
			}
			if ((near_pass || (single_pass && cand_t < near_backface)) && !rayQueryGetIntersectionFrontFaceEXT(query, false) && (flags & (RAY_SCENE_MATERIAL_TWO_SIDED | RAY_SCENE_MATERIAL_BLEND)) == 0u) {
				continue;
			}
			bool blend = has_blend_instances && (flags & RAY_SCENE_MATERIAL_BLEND) != 0u;
			if (!p_any && has_blend_instances) {
				if (rayQueryGetIntersectionTypeEXT(query, true) != gl_RayQueryCommittedIntersectionNoneEXT) {
					r_hit.t = rayQueryGetIntersectionTEXT(query, true);
					r_hit.instance = uint(rayQueryGetIntersectionInstanceCustomIndexEXT(query, true));
					r_hit.blend = committed_blend_inst == r_hit.instance &&
							r_hit.t == committed_blend_t &&
							uint(rayQueryGetIntersectionGeometryIndexEXT(query, true)) == committed_blend_geom &&
							uint(rayQueryGetIntersectionPrimitiveIndexEXT(query, true)) == committed_blend_prim;
				}
				RAY_SCENE_TIE_LIMIT(limit, r_hit, blend, tie_scale);
				if (cand_t >= limit) {
					continue;
				}
			}
#ifdef RAY_SCENE_ALPHA
			if (!ray_scene_alpha_passes(flags, triangle, index, rayQueryGetIntersectionBarycentricsEXT(query, false).yx, seed, !rayQueryGetIntersectionFrontFaceEXT(query, false), p_shadow)) {
				continue;
			}
#endif
			if (blend && RAY_SCENE_COVERAGE_MISSES(seed, triangle, index, ray_scene_materials.data[mat_idx].coverage)) {
				continue;
			}
			if (!p_any && has_blend_instances) {
				if (blend) {
					committed_blend_inst = index;
					committed_blend_geom = geom;
					committed_blend_prim = prim;
					committed_blend_t = cand_t;
				} else {
					committed_blend_inst = RAY_SCENE_NO_HIT;
				}
			}
			rayQueryConfirmIntersectionEXT(query);
		}
		committed = rayQueryGetIntersectionTypeEXT(query, true) != gl_RayQueryCommittedIntersectionNoneEXT;
		if (single_pass) {
			if (committed && rayQueryGetIntersectionTEXT(query, true) < near_backface) {
				uint instance = uint(rayQueryGetIntersectionInstanceCustomIndexEXT(query, true));
				uint triangle = ray_scene_hw_triangle(instance, uint(rayQueryGetIntersectionGeometryIndexEXT(query, true)), uint(rayQueryGetIntersectionPrimitiveIndexEXT(query, true)));
				uint flags = ray_scene_materials.data[ray_scene_hw_material(instance, triangle)].flags;
				if ((flags & skip_mask) != 0u || (!rayQueryGetIntersectionFrontFaceEXT(query, true) && (flags & (RAY_SCENE_MATERIAL_TWO_SIDED | RAY_SCENE_MATERIAL_BLEND)) == 0u)) {
					r_hit.t = p_t_max;
					r_hit.instance = RAY_SCENE_NO_HIT;
					r_hit.blend = false;
					committed = false;
					pass = 0u;
					continue;
				}
			}
			break;
		}
		if (committed || pass == 1u) {
			break;
		}
		pass = 1u;
	}

	if (!committed) {
		r_hit.t = p_t_max;
		r_hit.instance = RAY_SCENE_NO_HIT;
		r_hit.blend = false;
		return false;
	}
	r_hit.t = rayQueryGetIntersectionTEXT(query, true);
	r_hit.instance = uint(rayQueryGetIntersectionInstanceCustomIndexEXT(query, true));
	uint committed_geom = uint(rayQueryGetIntersectionGeometryIndexEXT(query, true));
	uint committed_prim = uint(rayQueryGetIntersectionPrimitiveIndexEXT(query, true));
	uint committed_pad = ray_scene_instances.data[r_hit.instance].pad;
	r_hit.triangle = ray_scene_hw_triangle_from(r_hit.instance, committed_pad, committed_geom, committed_prim);
	r_hit.backface = !rayQueryGetIntersectionFrontFaceEXT(query, true);
	r_hit.blend = !p_any && has_blend_instances &&
			committed_blend_inst == r_hit.instance &&
			r_hit.t == committed_blend_t &&
			committed_geom == committed_blend_geom &&
			committed_prim == committed_blend_prim;
#ifdef RAY_SCENE_POSITION_FETCH
	if (!p_any && (committed_pad & RAY_SCENE_HW_POSED) != 0u) {
		vec3 corners[3];
		rayQueryGetIntersectionTriangleVertexPositionsEXT(query, true, corners);
		r_hit.posed_normal = cross(corners[1] - corners[0], corners[2] - corners[0]);
		r_hit.posed_bary = rayQueryGetIntersectionBarycentricsEXT(query, true).yx;
	}
#endif
	if (p_any || r_hit.blend || (p_skip & RAY_SCENE_MATERIAL_BLEND) != 0u || !has_blend_instances) {
		return true;
	}

	float tie_floor = max(r_hit.t - RAY_SCENE_TIE_ABS(r_hit.t, tie_scale), 0.0);
	rayQueryInitializeEXT(query, ray_scene_tlas, gl_RayFlagsCullOpaqueEXT, cull_mask, p_origin, tie_floor, p_direction, RAY_SCENE_TIE_REACH(r_hit.t, tie_scale));
	while (rayQueryProceedEXT(query)) {
		uint index = uint(rayQueryGetIntersectionInstanceCustomIndexEXT(query, false));
		if (!exact && RAY_SCENE_CASTER_SKIPS(ray_scene_instances.data[index].layer_mask, p_caster_mask)) {
			continue;
		}
		uint inst_pad = ray_scene_instances.data[index].pad;
#ifdef RAY_SCENE_STATIC_ONLY
		if ((inst_pad & RAY_SCENE_HW_POSED) != 0u) {
			continue;
		}
#endif
		uint triangle = ray_scene_hw_triangle_from(index, inst_pad, uint(rayQueryGetIntersectionGeometryIndexEXT(query, false)), uint(rayQueryGetIntersectionPrimitiveIndexEXT(query, false)));
		uint mat_idx = ray_scene_hw_material(index, triangle);
		uint flags = ray_scene_materials.data[mat_idx].flags;
		if ((flags & (skip_mask | RAY_SCENE_MATERIAL_BLEND)) != RAY_SCENE_MATERIAL_BLEND) {
			continue;
		}
#ifdef RAY_SCENE_ALPHA
		if (!ray_scene_alpha_passes(flags, triangle, index, rayQueryGetIntersectionBarycentricsEXT(query, false).yx, seed, !rayQueryGetIntersectionFrontFaceEXT(query, false), p_shadow)) {
			continue;
		}
#endif
		if (RAY_SCENE_COVERAGE_MISSES(seed, triangle, index, ray_scene_materials.data[mat_idx].coverage)) {
			continue;
		}
		rayQueryConfirmIntersectionEXT(query);
	}
	if (rayQueryGetIntersectionTypeEXT(query, true) != gl_RayQueryCommittedIntersectionNoneEXT) {
		r_hit.t = rayQueryGetIntersectionTEXT(query, true);
		r_hit.instance = uint(rayQueryGetIntersectionInstanceCustomIndexEXT(query, true));
		uint blend_pad = ray_scene_instances.data[r_hit.instance].pad;
		r_hit.triangle = ray_scene_hw_triangle_from(r_hit.instance, blend_pad, uint(rayQueryGetIntersectionGeometryIndexEXT(query, true)), uint(rayQueryGetIntersectionPrimitiveIndexEXT(query, true)));
		r_hit.backface = !rayQueryGetIntersectionFrontFaceEXT(query, true);
		r_hit.blend = true;
#ifdef RAY_SCENE_POSITION_FETCH
		r_hit.posed_normal = vec3(0.0);
		r_hit.posed_bary = vec2(0.0);
		if ((blend_pad & RAY_SCENE_HW_POSED) != 0u) {
			vec3 corners[3];
			rayQueryGetIntersectionTriangleVertexPositionsEXT(query, true, corners);
			r_hit.posed_normal = cross(corners[1] - corners[0], corners[2] - corners[0]);
			r_hit.posed_bary = rayQueryGetIntersectionBarycentricsEXT(query, true).yx;
		}
#endif
	}
	return true;
}

bool ray_scene_trace_occluded_near(vec3 p_origin, vec3 p_direction, float p_t_max, bool p_shadow, uint p_skip, uint p_caster_mask, uint p_seed, float p_near_backface) {
	if (ray_scene.instance_count == 0u || !(p_t_max >= 0.0) || !ray_scene_finite(p_origin) || !ray_scene_finite(p_direction) || p_direction == vec3(0.0)) {
		return false;
	}

	uint seed = RAY_SCENE_COVERAGE_SEED(p_seed);
	uint skip_mask = RAY_SCENE_SKIP_MASK(p_shadow, p_skip);
	uint cull_mask = ray_scene_hw_cull_mask(p_caster_mask);
	bool exact = cull_mask != RAY_SCENE_HW_ALL_GROUPS;
	uint ray_flags = gl_RayFlagsTerminateOnFirstHitEXT | (exact ? gl_RayFlagsNoneEXT : gl_RayFlagsNoOpaqueEXT);
#ifdef RAY_SCENE_EXCLUDE
	if (exclude_count != 0u) {
		ray_flags |= gl_RayFlagsNoOpaqueEXT;
	}
#endif

	bool has_blend_instances = ray_scene_hw_remap.data[RAY_SCENE_HW_BLEND_INSTANCES] != 0u;
	float near_backface = clamp(p_near_backface, 0.0, p_t_max);
	rayQueryEXT query;
	uint pass = near_backface > 0.0 ? RAY_SCENE_HW_SINGLE_PASS : 1u;
	while (true) {
		bool near_pass = pass == 0u;
		bool single_pass = pass == RAY_SCENE_HW_SINGLE_PASS;
		if (pass == 1u && near_backface > 0.0 && near_backface >= p_t_max) {
			return false;
		}
		rayQueryInitializeEXT(query, ray_scene_tlas, near_pass ? ray_flags | gl_RayFlagsNoOpaqueEXT : ray_flags, cull_mask, p_origin, pass == 1u ? near_backface : 0.0, p_direction, near_pass ? near_backface : p_t_max);
		while (rayQueryProceedEXT(query)) {
			uint index = uint(rayQueryGetIntersectionInstanceCustomIndexEXT(query, false));
			if (!exact && RAY_SCENE_CASTER_SKIPS(ray_scene_instances.data[index].layer_mask, p_caster_mask)) {
				continue;
			}
			uint inst_pad = ray_scene_instances.data[index].pad;
#ifdef RAY_SCENE_STATIC_ONLY
			if ((inst_pad & RAY_SCENE_HW_POSED) != 0u) {
				continue;
			}
#endif
			uint geom = uint(rayQueryGetIntersectionGeometryIndexEXT(query, false));
			uint prim = uint(rayQueryGetIntersectionPrimitiveIndexEXT(query, false));
			uint triangle = ray_scene_hw_triangle_from(index, inst_pad, geom, prim);
			uint mat_idx = ray_scene_hw_material(index, triangle);
#ifdef RAY_SCENE_EXCLUDE
			if (exclude_count != 0u && ray_scene_excluded(mat_idx)) {
				continue;
			}
#endif
			uint flags = ray_scene_materials.data[mat_idx].flags;
			if ((flags & skip_mask) != 0u) {
				continue;
			}
			if ((near_pass || (single_pass && rayQueryGetIntersectionTEXT(query, false) < near_backface)) && !rayQueryGetIntersectionFrontFaceEXT(query, false) && (flags & (RAY_SCENE_MATERIAL_TWO_SIDED | RAY_SCENE_MATERIAL_BLEND)) == 0u) {
				continue;
			}
#ifdef RAY_SCENE_ALPHA
			if (!ray_scene_alpha_passes(flags, triangle, index, rayQueryGetIntersectionBarycentricsEXT(query, false).yx, seed, !rayQueryGetIntersectionFrontFaceEXT(query, false), p_shadow)) {
				continue;
			}
#endif
			if (has_blend_instances && (flags & RAY_SCENE_MATERIAL_BLEND) != 0u && RAY_SCENE_COVERAGE_MISSES(seed, triangle, index, ray_scene_materials.data[mat_idx].coverage)) {
				continue;
			}
			rayQueryConfirmIntersectionEXT(query);
		}
		bool committed = rayQueryGetIntersectionTypeEXT(query, true) != gl_RayQueryCommittedIntersectionNoneEXT;
		if (single_pass) {
			if (committed && rayQueryGetIntersectionTEXT(query, true) < near_backface) {
				uint instance = uint(rayQueryGetIntersectionInstanceCustomIndexEXT(query, true));
				uint triangle = ray_scene_hw_triangle(instance, uint(rayQueryGetIntersectionGeometryIndexEXT(query, true)), uint(rayQueryGetIntersectionPrimitiveIndexEXT(query, true)));
				uint flags = ray_scene_materials.data[ray_scene_hw_material(instance, triangle)].flags;
				if ((flags & skip_mask) != 0u || (!rayQueryGetIntersectionFrontFaceEXT(query, true) && (flags & (RAY_SCENE_MATERIAL_TWO_SIDED | RAY_SCENE_MATERIAL_BLEND)) == 0u)) {
					pass = 0u;
					continue;
				}
			}
			return committed;
		}
		if (committed || pass == 1u) {
			return committed;
		}
		pass = 1u;
	}
	return false;
}
