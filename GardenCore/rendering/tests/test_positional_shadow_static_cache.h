/**************************************************************************/
/*  test_positional_shadow_static_cache.h                                 */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#pragma once

#include "GardenCore/rendering/gi_stack/positional_shadow_static_cache.h"
#include "core/templates/local_vector.h"
#include "tests/test_macros.h"

namespace TestPositionalShadowStaticCache {

struct FakeScenario;
struct FakeInstance;

struct FakeGeom {
	bool can_cast_shadows = true;
	bool material_is_animated = false;
	int geometry_instance = 0;
	LocalVector<FakeInstance *> lights{};
};

struct FakeInstance {
	RSE::InstanceType base_type = RSE::INSTANCE_MESH;
	bool visible = true;
	bool no_raster_shadow = false;
	uint32_t layer_mask = 1;
	int array_index = 0;
	RID base;
	RID skeleton;
	RID mesh_instance;
	FakeScenario *scenario = nullptr;
	void *base_data = nullptr;
	bool moved_in_scenario = false;
};

struct FakeInstanceData {
	static bool casts_raster_shadow(bool p_can, bool p_no_raster) { return p_can && !p_no_raster; }
};

struct FakeScenario {
	LocalVector<FakeInstanceData> instance_data;
};

struct FakeLightData {
	int dyn_dirty = 0;
	int static_dirty = 0;
	uint64_t static_shadow_version = 1;
	void make_shadow_dirty() { dyn_dirty++; }
	void make_static_shadow_dirty() {
		static_shadow_version++;
		static_dirty++;
		make_shadow_dirty();
	}
};

struct FakeRenderShadowData {
	bool static_cache_hit = false;
	bool static_cache_rebuild = false;
	bool force_dual_paraboloid = false;
	LocalVector<int> instances;
	LocalVector<int> static_instances;
};

struct FakeLightStorage {
	bool ensure_ok = true;
	bool valid = false;
	RID static_fb = RID::from_uint64(11);
	RID static_tex = RID::from_uint64(12);
	RID atlas_tex = RID::from_uint64(13);
	bool ensure_shadow_atlas_static_atlas(RID) { return ensure_ok; }
	RID shadow_atlas_get_static_fb(RID) { return static_fb; }
	RID shadow_atlas_get_static_texture(RID) { return static_tex; }
	RID shadow_atlas_get_texture(RID) { return atlas_tex; }
	bool shadow_atlas_is_light_static_valid(RID, RID, uint64_t) { return valid; }
};

TEST_CASE("[PositionalShadowCache] Dynamic casters dirty dynamic shadow only while static casters invalidate static version") {
	FakeScenario sc;
	sc.instance_data.resize(2);
	FakeGeom static_geom{ true, false, 1 };
	FakeGeom skinned_geom{ true, false, 2 };

	FakeInstance static_inst;
	static_inst.scenario = &sc;
	static_inst.array_index = 0;
	static_inst.base_data = &static_geom;

	FakeInstance skinned_inst;
	skinned_inst.scenario = &sc;
	skinned_inst.array_index = 1;
	skinned_inst.skeleton = RID::from_uint64(99);
	skinned_inst.base_data = &skinned_geom;

	FakeLightData light;
	mark_positional_light_shadow_dirty_for_geom<FakeInstance, FakeInstanceData, FakeGeom>(&skinned_inst, &light);
	CHECK(light.dyn_dirty == 1);
	CHECK(light.static_dirty == 0);
	CHECK(light.static_shadow_version == 1);

	mark_positional_light_shadow_dirty_for_geom<FakeInstance, FakeInstanceData, FakeGeom>(&static_inst, &light);
	CHECK(light.dyn_dirty == 2);
	CHECK(light.static_dirty == 1);
	CHECK(light.static_shadow_version == 2);
}

TEST_CASE("[PositionalShadowCache] The first move of a kept caster drops the kept layer of its lamps") {
	FakeScenario sc;
	sc.instance_data.resize(1);
	FakeLightData light;
	FakeInstance lamp;
	lamp.base_type = RSE::INSTANCE_LIGHT;
	lamp.base_data = &light;
	FakeGeom geom{ true, false, 1 };
	geom.lights.push_back(&lamp);
	FakeInstance door;
	door.scenario = &sc;
	door.base_data = &geom;

	door.array_index = -1;
	note_positional_shadow_caster_moves<FakeInstance, FakeInstanceData, FakeGeom, FakeLightData>(&door);
	CHECK_FALSE(is_positional_dynamic_shadow_caster<FakeInstance, FakeInstanceData, FakeGeom>(&door));
	CHECK(light.static_dirty == 0);

	door.array_index = 0;
	note_positional_shadow_caster_moves<FakeInstance, FakeInstanceData, FakeGeom, FakeLightData>(&door);
	CHECK(is_positional_dynamic_shadow_caster<FakeInstance, FakeInstanceData, FakeGeom>(&door));
	CHECK(light.static_dirty == 1);
	CHECK(light.static_shadow_version == 2);

	note_positional_shadow_caster_moves<FakeInstance, FakeInstanceData, FakeGeom, FakeLightData>(&door);
	mark_positional_light_shadow_dirty_for_geom<FakeInstance, FakeInstanceData, FakeGeom>(&door, &light);
	CHECK(light.static_dirty == 1);
}

TEST_CASE("[PositionalShadowCache] Caster collection routes static vs dynamic cleanly across rebuild and hit") {
	FakeScenario sc;
	sc.instance_data.resize(3);
	FakeGeom g_static{ true, false, 10 };
	FakeGeom g_skinned{ true, false, 20 };
	FakeGeom g_anim{ true, true, 30 };

	FakeInstance i_static;
	i_static.scenario = &sc;
	i_static.array_index = 0;
	i_static.base_data = &g_static;

	FakeInstance i_skinned;
	i_skinned.scenario = &sc;
	i_skinned.array_index = 1;
	i_skinned.skeleton = RID::from_uint64(7);
	i_skinned.base_data = &g_skinned;

	FakeInstance i_anim;
	i_anim.scenario = &sc;
	i_anim.array_index = 2;
	i_anim.base_data = &g_anim;

	LocalVector<FakeInstance *> list;
	list.push_back(&i_static);
	list.push_back(&i_skinned);
	list.push_back(&i_anim);

	FakeRenderShadowData rs_static;
	bool anim = collect_positional_shadow_casters<FakeInstance, FakeInstanceData, FakeGeom>(
			list, 1, PositionalShadowCollectPolicy{ false, false, true, false }, rs_static, [](RID) { return false; }, [](const FakeInstance *) {});
	CHECK(anim);
	CHECK(rs_static.static_instances.size() == 1);
	CHECK(rs_static.static_instances[0] == 10);
	CHECK(rs_static.instances.size() == 0);

	FakeRenderShadowData rs_hit;
	collect_positional_shadow_casters<FakeInstance, FakeInstanceData, FakeGeom>(
			list, 1, PositionalShadowCollectPolicy{ true, false, false, false }, rs_hit, [](RID) { return false; }, [](const FakeInstance *) {});
	CHECK(rs_hit.static_instances.size() == 0);
	CHECK(rs_hit.instances.size() == 2);
	CHECK(rs_hit.instances[0] == 20);
	CHECK(rs_hit.instances[1] == 30);
}

TEST_CASE("[PositionalShadowCache] A still caster on a layer the lamp does not track is never kept") {
	FakeGeom geom{ true, false, 10 };
	FakeInstance caster;
	caster.base_data = &geom;
	caster.layer_mask = 2;
	LocalVector<FakeInstance *> list;
	list.push_back(&caster);
	for (const uint32_t tracked : { 1u, 3u }) {
		FakeRenderShadowData kept;
		collect_positional_shadow_casters<FakeInstance, FakeInstanceData, FakeGeom>(
				list, 2, PositionalShadowCollectPolicy{ false, false, true, false, tracked }, kept, [](RID) { return false; }, [](const FakeInstance *) {});
		FakeRenderShadowData live;
		collect_positional_shadow_casters<FakeInstance, FakeInstanceData, FakeGeom>(
				list, 2, PositionalShadowCollectPolicy{ true, false, false, false, tracked }, live, [](RID) { return false; }, [](const FakeInstance *) {});
		CHECK(kept.static_instances.size() == (tracked == 3u ? 1u : 0u));
		CHECK(live.instances.size() == (tracked == 3u ? 0u : 1u));
	}
}

TEST_CASE("[PositionalShadowCache] Overlay preparation emits static pass only on rebuild and preserves force_dual_paraboloid") {
	FakeLightStorage ls;
	RID atlas = RID::from_uint64(1);
	RID light = RID::from_uint64(2);

	bool hit = false;
	bool rebuild = false;
	CHECK(query_positional_static_shadow_state(&ls, atlas, light, 1, hit, rebuild));
	CHECK_FALSE(hit);
	CHECK(rebuild);

	ls.valid = true;
	CHECK(query_positional_static_shadow_state(&ls, atlas, light, 1, hit, rebuild));
	CHECK(hit);
	CHECK_FALSE(rebuild);

	FakeRenderShadowData rs_rebuild;
	rs_rebuild.static_cache_rebuild = true;
	int emitted = 0;
	ShadowStaticCacheOverride ov_r = prepare_positional_shadow_static_overlay(rs_rebuild, atlas, &ls, [&](const ShadowStaticCacheOverride &p_ov) {
		emitted++;
		CHECK(p_ov.override_fb == ls.static_fb);
	});
	CHECK(emitted == 1);
	CHECK(ov_r.copy_from_tex == ls.static_tex);
	CHECK(ov_r.copy_to_tex == ls.atlas_tex);
	CHECK_FALSE(positional_shadow_clears_region(rs_rebuild, ov_r));

	FakeRenderShadowData rs_hit;
	rs_hit.static_cache_hit = true;
	rs_hit.force_dual_paraboloid = true;
	ShadowStaticCacheOverride ov_h = prepare_positional_shadow_static_overlay(rs_hit, atlas, &ls, [&](const ShadowStaticCacheOverride &) {
		emitted++;
	});
	CHECK(emitted == 1);
	CHECK(ov_h.force_dual_paraboloid);
	CHECK(ov_h.copy_from_tex == ls.static_tex);
	CHECK_FALSE(positional_shadow_clears_region(rs_hit, ov_h));
}

} // namespace TestPositionalShadowStaticCache
