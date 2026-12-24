/**************************************************************************/
/*  test_directional_shadow_static_cache.h                                */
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

#include "GardenCore/rendering/gi_stack/directional_shadow_static_cache.h"
#include "core/templates/local_vector.h"

#include "tests/test_macros.h"

namespace TestDirectionalShadowStaticCache {

static DirectionalCascadeCache make_cascade(real_t p_half_xy, real_t p_z_min, real_t p_z_max, uint64_t p_version) {
	DirectionalCascadeCache cc;
	cc.valid = true;
	cc.light_basis = Basis();
	cc.x_min = -p_half_xy;
	cc.x_max = p_half_xy;
	cc.y_min = -p_half_xy;
	cc.y_max = p_half_xy;
	cc.z_min_cam = p_z_min;
	cc.z_max = p_z_max;
	cc.scenario_static_version = p_version;
	return cc;
}

TEST_CASE("[ShadowCache] Distant cell AABB invalidates only far cascades while near cascades stay cached") {
	StaticShadowInvalidationLog log;
	DirectionalCascadeCache c0 = make_cascade(15.0, -20.0, 20.0, log.version);
	DirectionalCascadeCache c1 = make_cascade(50.0, -60.0, 60.0, log.version);
	DirectionalCascadeCache c3 = make_cascade(300.0, -300.0, 300.0, log.version);

	log.invalidate_aabb(AABB(Vector3(180.0, 0.0, 10.0), Vector3(10.0, 8.0, 10.0)));
	log.invalidate_aabb(AABB(Vector3(195.0, 0.0, 15.0), Vector3(12.0, 6.0, 12.0)));
	log.invalidate_aabb(AABB(Vector3(200.0, 1.0, 18.0), Vector3(8.0, 5.0, 8.0)));
	log.seal_frame();

	CHECK(log.version == 3);
	CHECK_FALSE(log.affects_cascade(c0.scenario_static_version, c0));
	CHECK_FALSE(log.affects_cascade(c1.scenario_static_version, c1));
	CHECK(log.affects_cascade(c3.scenario_static_version, c3));
}

TEST_CASE("[ShadowCache] Sunward caster in front of cascade Z invalidates; caster behind z_min_cam does not") {
	StaticShadowInvalidationLog log;
	DirectionalCascadeCache c0 = make_cascade(20.0, -20.0, 20.0, log.version);

	log.invalidate_aabb(AABB(Vector3(-2.0, -2.0, -80.0), Vector3(4.0, 4.0, 4.0)));
	log.seal_frame();
	CHECK_FALSE(log.affects_cascade(c0.scenario_static_version, c0));
	c0.scenario_static_version = log.version;

	log.invalidate_aabb(AABB(Vector3(-2.0, -2.0, 150.0), Vector3(4.0, 4.0, 4.0)));
	log.seal_frame();
	CHECK(log.affects_cascade(c0.scenario_static_version, c0));
}

TEST_CASE("[ShadowCache] Ring overflow and invalidate_all fall back conservatively") {
	StaticShadowInvalidationLog log;
	DirectionalCascadeCache c0 = make_cascade(10.0, -10.0, 10.0, log.version);

	for (uint32_t i = 0; i < StaticShadowInvalidationLog::RING_SIZE + 2; i++) {
		log.invalidate_aabb(AABB(Vector3(500.0, 0.0, 0.0), Vector3(2.0, 2.0, 2.0)));
		log.seal_frame();
	}
	CHECK(log.affects_cascade(c0.scenario_static_version, c0));

	c0.scenario_static_version = log.version;
	log.invalidate_all();
	log.seal_frame();
	CHECK(log.affects_cascade(c0.scenario_static_version, c0));
}

TEST_CASE("[ShadowCache] Visibility-range static casters stay cached and invalidate only on transition") {
	struct FakeGeom {
		bool material_is_animated = false;
	};
	struct FakeScenario;
	struct FakeInstance {
		RSE::InstanceType base_type = RSE::INSTANCE_MESH;
		int array_index = -1;
		FakeScenario *scenario = nullptr;
		RID skeleton;
		uint8_t static_shadow_cached_cascades = 0;
		uint32_t static_shadow_spread_id = 0;
		FakeGeom *base_data = nullptr;
		AABB transformed_aabb;
		AABB prev_transformed_aabb;
		int visibility_index = 42;
		void *visibility_parent = nullptr;
		float visibility_range_begin = 0.0f;
		float visibility_range_end = 150.0f;
	};
	struct FakeInstanceData {
		enum {
			FLAG_BASE_TYPE_MASK = 0xFF,
			FLAG_DYNAMIC_SHADOW_CASTER = (1 << 28),
			FLAG_STATIC_SHADOW_VIS_HIDDEN = (1 << 29),
		};
		static bool casts_raster_shadow(uint32_t) { return true; }
		uint32_t flags = RSE::INSTANCE_MESH;
		FakeInstance *instance = nullptr;
	};
	struct FakeScenario {
		StaticShadowInvalidationLog static_shadow_invalidation;
		Vector<FakeInstanceData> instance_data;
	};

	FakeGeom geom;
	FakeInstance inst;
	inst.base_data = &geom;
	inst.transformed_aabb = AABB(Vector3(2.0, 2.0, 0.0), Vector3(4.0, 4.0, 4.0));
	FakeInstanceData idata;
	idata.instance = &inst;
	FakeScenario scenario;
	inst.scenario = &scenario;

	CHECK(is_dynamic_directional_shadow_caster<FakeInstanceData, FakeGeom>(idata, RSE::INSTANCE_MESH));

	DirectionalCascadeCache c0 = make_cascade(10.0, -10.0, 10.0, scenario.static_shadow_invalidation.version);

	CHECK_FALSE(sync_static_shadow_visibility_transition<FakeInstanceData, FakeGeom>(idata, &scenario, true, true));
	CHECK_FALSE(scenario.static_shadow_invalidation.affects_cascade(c0.scenario_static_version, c0));
	CHECK_FALSE(sync_static_shadow_visibility_transition<FakeInstanceData, FakeGeom>(idata, &scenario, false, true));
	CHECK_FALSE(scenario.static_shadow_invalidation.affects_cascade(c0.scenario_static_version, c0));

	inst.visibility_range_begin = 50.0f;
	CHECK_FALSE(is_dynamic_directional_shadow_caster<FakeInstanceData, FakeGeom>(idata, RSE::INSTANCE_MESH));

	CHECK_FALSE(sync_static_shadow_visibility_transition<FakeInstanceData, FakeGeom>(idata, &scenario, false, true));
	CHECK_FALSE(scenario.static_shadow_invalidation.affects_cascade(c0.scenario_static_version, c0));

	CHECK_FALSE(sync_static_shadow_visibility_transition<FakeInstanceData, FakeGeom>(idata, &scenario, true, true));
	CHECK((idata.flags & FakeInstanceData::FLAG_STATIC_SHADOW_VIS_HIDDEN) != 0);
	scenario.static_shadow_invalidation.seal_frame();
	CHECK(scenario.static_shadow_invalidation.affects_cascade(c0.scenario_static_version, c0));

	c0.scenario_static_version = scenario.static_shadow_invalidation.version;
	CHECK_FALSE(sync_static_shadow_visibility_transition<FakeInstanceData, FakeGeom>(idata, &scenario, true, true));
	CHECK_FALSE(scenario.static_shadow_invalidation.affects_cascade(c0.scenario_static_version, c0));

	CHECK(sync_static_shadow_visibility_transition<FakeInstanceData, FakeGeom>(idata, &scenario, false, true));
	CHECK((idata.flags & FakeInstanceData::FLAG_STATIC_SHADOW_VIS_HIDDEN) == 0);
	scenario.static_shadow_invalidation.seal_frame();
	CHECK(scenario.static_shadow_invalidation.affects_cascade(c0.scenario_static_version, c0));

	inst.visibility_range_begin = 0.0f;
	inst.visibility_range_end = 0.0f;
	c0.scenario_static_version = scenario.static_shadow_invalidation.version;
	CHECK_FALSE(sync_static_shadow_visibility_transition<FakeInstanceData, FakeGeom>(idata, &scenario, true, true));
	CHECK_FALSE(scenario.static_shadow_invalidation.affects_cascade(c0.scenario_static_version, c0));

	bool was_range_end_only = is_range_end_only_visibility(&inst);
	inst.visibility_range_end = 80.0f;
	invalidate_static_shadow_on_visibility_range_flip<FakeInstanceData>(&inst, was_range_end_only);
	scenario.static_shadow_invalidation.seal_frame();
	CHECK(scenario.static_shadow_invalidation.affects_cascade(c0.scenario_static_version, c0));

	c0.scenario_static_version = scenario.static_shadow_invalidation.version;
	was_range_end_only = is_range_end_only_visibility(&inst);
	inst.visibility_range_end = 0.0f;
	invalidate_static_shadow_on_visibility_range_flip<FakeInstanceData>(&inst, was_range_end_only);
	scenario.static_shadow_invalidation.seal_frame();
	CHECK(scenario.static_shadow_invalidation.affects_cascade(c0.scenario_static_version, c0));
}

TEST_CASE("[ShadowCache] Disjoint far AABBs in same frame do not invalidate near cascade") {
	StaticShadowInvalidationLog log;
	DirectionalCascadeCache c0 = make_cascade(10.0, -10.0, 10.0, log.version);

	log.invalidate_aabb(AABB(Vector3(-120.0, 0.0, -40.0), Vector3(4.0, 4.0, 4.0)));
	log.invalidate_aabb(AABB(Vector3(120.0, 0.0, 40.0), Vector3(4.0, 4.0, 4.0)));
	log.seal_frame();

	CHECK_FALSE(log.affects_cascade(c0.scenario_static_version, c0));
}

TEST_CASE("[ShadowCache] Bulk cell-streaming far AABBs do not overflow ring or invalidate near cascades") {
	StaticShadowInvalidationLog log;
	DirectionalCascadeCache c0 = make_cascade(15.0, -20.0, 20.0, log.version);
	DirectionalCascadeCache c1 = make_cascade(50.0, -60.0, 60.0, log.version);
	DirectionalCascadeCache c3 = make_cascade(300.0, -300.0, 300.0, log.version);

	for (int i = 0; i < 256; i++) {
		log.invalidate_aabb(AABB(Vector3(160.0 + real_t(i % 16) * 6.0, 0.0, real_t(i / 16) * 6.0), Vector3(2.0, 2.0, 2.0)));
	}
	log.seal_frame();

	CHECK_FALSE(log.affects_cascade(c0.scenario_static_version, c0));
	CHECK_FALSE(log.affects_cascade(c1.scenario_static_version, c1));
	CHECK(log.affects_cascade(c3.scenario_static_version, c3));
}

TEST_CASE("[ShadowCache] Settled dynamic caster promotes back to static and re-demotes on move") {
	struct FakeGeom {
		bool material_is_animated = false;
	};
	struct FakeScenario;
	struct FakeInstance {
		RSE::InstanceType base_type = RSE::INSTANCE_MESH;
		int array_index = 0;
		FakeScenario *scenario = nullptr;
		RID skeleton;
		uint8_t static_shadow_cached_cascades = 0;
		uint32_t static_shadow_spread_id = 0;
		FakeGeom *base_data = nullptr;
		AABB transformed_aabb = AABB(Vector3(1.0, 1.0, 0.0), Vector3(2.0, 2.0, 2.0));
		AABB prev_transformed_aabb;
		uint64_t static_shadow_last_mutated_frame = 0;
		void *visibility_parent = nullptr;
		float visibility_range_begin = 0.0f;
		float visibility_range_end = 0.0f;
	};
	struct FakeInstanceData {
		enum {
			FLAG_BASE_TYPE_MASK = 0xFF,
			FLAG_DYNAMIC_SHADOW_CASTER = (1 << 28),
		};
		static bool casts_raster_shadow(uint32_t) { return true; }
		uint32_t flags = RSE::INSTANCE_MESH;
		FakeInstance *instance = nullptr;
	};
	struct FakeScenario {
		StaticShadowInvalidationLog static_shadow_invalidation;
		LocalVector<FakeInstanceData> instance_data;
	};

	FakeGeom geom;
	FakeScenario scenario;
	FakeInstance inst;
	inst.base_data = &geom;
	inst.scenario = &scenario;
	FakeInstanceData idata;
	idata.instance = &inst;
	scenario.instance_data.push_back(idata);

	mark_dynamic_shadow_caster_on_transform<FakeInstance, FakeInstanceData>(&inst, 10);
	CHECK((scenario.instance_data[0].flags & FakeInstanceData::FLAG_DYNAMIC_SHADOW_CASTER) != 0);
	scenario.static_shadow_invalidation.seal_frame();
	DirectionalCascadeCache c0 = make_cascade(10.0, -10.0, 10.0, scenario.static_shadow_invalidation.version);

	CHECK_FALSE(try_promote_settled_dynamic_shadow_caster<FakeInstanceData, FakeGeom>(scenario.instance_data[0], RSE::INSTANCE_MESH, &scenario, 10 + STATIC_SHADOW_SETTLE_FRAMES - 1, true));
	CHECK((scenario.instance_data[0].flags & FakeInstanceData::FLAG_DYNAMIC_SHADOW_CASTER) != 0);

	CHECK(try_promote_settled_dynamic_shadow_caster<FakeInstanceData, FakeGeom>(scenario.instance_data[0], RSE::INSTANCE_MESH, &scenario, 10 + STATIC_SHADOW_SETTLE_FRAMES, true));
	CHECK((scenario.instance_data[0].flags & FakeInstanceData::FLAG_DYNAMIC_SHADOW_CASTER) == 0);
	scenario.static_shadow_invalidation.seal_frame();
	CHECK(scenario.static_shadow_invalidation.affects_cascade(c0.scenario_static_version, c0));

	c0.scenario_static_version = scenario.static_shadow_invalidation.version;
	mark_dynamic_shadow_caster_on_transform<FakeInstance, FakeInstanceData>(&inst, 500);
	CHECK((scenario.instance_data[0].flags & FakeInstanceData::FLAG_DYNAMIC_SHADOW_CASTER) != 0);
	scenario.static_shadow_invalidation.seal_frame();
	CHECK(scenario.static_shadow_invalidation.affects_cascade(c0.scenario_static_version, c0));

	geom.material_is_animated = true;
	CHECK_FALSE(try_promote_settled_dynamic_shadow_caster<FakeInstanceData, FakeGeom>(scenario.instance_data[0], RSE::INSTANCE_MESH, &scenario, 1000, true));
	CHECK((scenario.instance_data[0].flags & FakeInstanceData::FLAG_DYNAMIC_SHADOW_CASTER) != 0);
}

TEST_CASE("[ShadowCache] Per-cascade range-end routing caches long-range buildings and keeps short-range props dynamic") {
	struct FakeInst {
		void *visibility_parent = nullptr;
		float visibility_range_begin = 0.0f;
		float visibility_range_end = 0.0f;
		AABB transformed_aabb = AABB(Vector3(), Vector3(10.0, 10.0, 10.0));
	};
	FakeInst inst;
	inst.visibility_range_end = 34.0f;
	CHECK(is_range_end_dynamic_for_cascade(&inst, 40.0));
	inst.visibility_range_end = 150.0f;
	CHECK_FALSE(is_range_end_dynamic_for_cascade(&inst, 40.0));
	CHECK(is_range_end_dynamic_for_cascade(&inst, 120.0));

	struct FakeGeom { bool material_is_animated = false; };
	struct FakeScenario;
	struct FakeVisInst {
		RSE::InstanceType base_type = RSE::INSTANCE_MESH;
		int array_index = 0;
		FakeScenario *scenario = nullptr;
		RID skeleton;
		uint8_t static_shadow_cached_cascades = 0;
		uint32_t static_shadow_spread_id = 0;
		FakeGeom *base_data = nullptr;
		AABB transformed_aabb = AABB(Vector3(1.0, 1.0, 0.0), Vector3(4.0, 4.0, 4.0));
		void *visibility_parent = nullptr;
		float visibility_range_begin = 0.0f;
		float visibility_range_end = 150.0f;
	};
	struct FakeVisData {
		enum { FLAG_BASE_TYPE_MASK = 0xFF, FLAG_DYNAMIC_SHADOW_CASTER = (1 << 28), FLAG_STATIC_SHADOW_VIS_HIDDEN = (1 << 29) };
		uint32_t flags = RSE::INSTANCE_MESH;
		FakeVisInst *instance = nullptr;
	};
	struct FakeScenario { StaticShadowInvalidationLog static_shadow_invalidation; };
	FakeGeom g;
	FakeScenario sc;
	FakeVisInst vi;
	vi.base_data = &g;
	vi.scenario = &sc;
	FakeVisData vd;
	vd.instance = &vi;
	DirectionalCascadeCache c0 = make_cascade(10.0, -10.0, 10.0, sc.static_shadow_invalidation.version);
	CHECK_FALSE(sync_static_shadow_visibility_transition<FakeVisData, FakeGeom>(vd, &sc, true, true, 40.0));
	CHECK((vd.flags & FakeVisData::FLAG_STATIC_SHADOW_VIS_HIDDEN) != 0);
	sc.static_shadow_invalidation.seal_frame();
	CHECK(sc.static_shadow_invalidation.affects_cascade(c0.scenario_static_version, c0));
	c0.scenario_static_version = sc.static_shadow_invalidation.version;
	CHECK(sync_static_shadow_visibility_transition<FakeVisData, FakeGeom>(vd, &sc, false, true, 40.0));
	CHECK((vd.flags & FakeVisData::FLAG_STATIC_SHADOW_VIS_HIDDEN) == 0);
	sc.static_shadow_invalidation.seal_frame();
	CHECK(sc.static_shadow_invalidation.affects_cascade(c0.scenario_static_version, c0));
}

TEST_CASE("[ShadowCache] In-range visibility_range_end caster bakes statically and skips dynamic draws on hit") {
	struct FakeInst {
		void *visibility_parent = nullptr;
		float visibility_range_begin = 0.0f;
		float visibility_range_end = 80.0f;
		float visibility_range_end_margin = 4.0f;
		AABB transformed_aabb = AABB(Vector3(), Vector3(2.0, 2.0, 2.0));
	};
	FakeInst inst;
	CHECK_FALSE(is_range_end_dynamic_for_cascade(&inst, 45.0, 20.0));
	CHECK_FALSE(is_range_end_dynamic_for_cascade(&inst, 200.0, 30.0, inst.visibility_range_end_margin));
	CHECK(is_range_end_dynamic_for_cascade(&inst, 45.0, 72.0, inst.visibility_range_end_margin));

	struct FakeCascade {
		bool static_cache_hit = false;
		bool static_cache_rebuild = false;
		bool static_cache_append = false;
		real_t split = 45.0;
	};
	LocalVector<int> st;
	LocalVector<int> dy;
	bool vis = false;
	uint8_t cached_mask = 0;

	FakeCascade rebuild_cc{ false, true };
	route_directional_shadow_caster(rebuild_cc, false, DirectionalShadowRouteTarget<LocalVector<int>, int>{ &st, &dy, 7, &vis }, []() { return true; }, []() { return true; }, &cached_mask, 0x02);
	CHECK(st.size() == 1);
	CHECK(dy.size() == 0);
	CHECK(cached_mask == 0x02);

	FakeCascade append_cc{ true, false, true };
	uint8_t append_mask = 0;
	route_directional_shadow_caster(append_cc, false, DirectionalShadowRouteTarget<LocalVector<int>, int>{ &st, &dy, 8, &vis }, []() { return true; }, []() { return true; }, &append_mask, 0x02);
	CHECK(st.size() == 2);
	CHECK(dy.size() == 0);
	CHECK(append_mask == 0x02);

	FakeCascade hit_cc{ true, false };
	route_directional_shadow_caster(hit_cc, false, DirectionalShadowRouteTarget<LocalVector<int>, int>{ &st, &dy, 7, &vis }, []() { return true; }, []() { return true; }, &cached_mask, 0x02);
	CHECK(dy.size() == 0);

	const bool missing_on_hit = is_range_end_caster_missing_from_static(hit_cc, &inst, 20.0);
	CHECK(missing_on_hit);
	route_directional_shadow_caster(hit_cc, missing_on_hit, DirectionalShadowRouteTarget<LocalVector<int>, int>{ &st, &dy, 7, &vis }, []() { return true; }, []() { return true; }, &cached_mask, 0x04);
	CHECK(dy.size() == 1);

	CHECK_FALSE(is_range_end_caster_missing_from_static(rebuild_cc, &inst, 20.0));
	CHECK(is_range_end_caster_missing_from_static(rebuild_cc, &inst, 74.0));
	CHECK_FALSE(is_range_end_caster_missing_from_static(append_cc, &inst, 20.0));
	CHECK(st.size() == 2);
}

TEST_CASE("[ShadowCache] Masked visibility-transition invalidation skips far cascades where caster is dynamic") {
	struct FakeCascade { real_t split = 0.0; };
	struct FakeShadow {
		uint32_t cascade_count = 4;
		FakeCascade cascades[4] = { { 15.0 }, { 45.0 }, { 110.0 }, { 200.0 } };
	};
	struct FakeGeom { bool material_is_animated = false; };
	struct FakeScenario;
	struct FakeInst {
		RSE::InstanceType base_type = RSE::INSTANCE_MESH;
		int array_index = 0;
		FakeScenario *scenario = nullptr;
		RID skeleton;
		uint8_t static_shadow_cached_cascades = 0;
		uint32_t static_shadow_spread_id = 0;
		FakeGeom *base_data = nullptr;
		AABB transformed_aabb = AABB(Vector3(1.0, 1.0, 0.0), Vector3(4.0, 4.0, 4.0));
		void *visibility_parent = nullptr;
		float visibility_range_begin = 0.0f;
		float visibility_range_end = 80.0f;
	};
	struct FakeData {
		enum { FLAG_BASE_TYPE_MASK = 0xFF, FLAG_DYNAMIC_SHADOW_CASTER = (1 << 28), FLAG_STATIC_SHADOW_VIS_HIDDEN = (1 << 29) };
		uint32_t flags = RSE::INSTANCE_MESH;
		FakeInst *instance = nullptr;
	};
	struct FakeScenario { StaticShadowInvalidationLog static_shadow_invalidation; };

	FakeShadow sh;
	FakeGeom g;
	FakeScenario sc;
	FakeInst vi;
	vi.base_data = &g;
	vi.scenario = &sc;
	FakeData vd;
	vd.instance = &vi;

	const uint8_t mask = static_shadow_cascade_mask_for_instance(sh, &vi);
	CHECK(mask == 0x01);

	DirectionalCascadeCache c0 = make_cascade(20.0, -20.0, 20.0, sc.static_shadow_invalidation.version);
	DirectionalCascadeCache c2 = make_cascade(120.0, -120.0, 120.0, sc.static_shadow_invalidation.version);
	DirectionalCascadeCache c3 = make_cascade(250.0, -250.0, 250.0, sc.static_shadow_invalidation.version);

	CHECK_FALSE(sync_static_shadow_visibility_transition<FakeData, FakeGeom>(vd, &sc, true, true, 15.0, mask));
	sc.static_shadow_invalidation.seal_frame();

	CHECK(sc.static_shadow_invalidation.affects_cascade(c0.scenario_static_version, c0, 0));
	CHECK_FALSE(sc.static_shadow_invalidation.affects_cascade(c2.scenario_static_version, c2, 2));
	CHECK_FALSE(sc.static_shadow_invalidation.affects_cascade(c3.scenario_static_version, c3, 3));
}

TEST_CASE("[ShadowCache] Crossing the range end marks only the caster and waits for the redraw interval") {
	struct FakeGeom { bool material_is_animated = false; };
	struct FakeScenario { StaticShadowInvalidationLog static_shadow_invalidation; };
	struct FakeInst {
		RID skeleton;
		uint8_t static_shadow_cached_cascades = 0x01;
		uint32_t static_shadow_spread_id = 0;
		FakeGeom *base_data = nullptr;
		AABB transformed_aabb = AABB(Vector3(1.0, 1.0, 0.0), Vector3(4.0, 4.0, 4.0));
		void *visibility_parent = nullptr;
		float visibility_range_begin = 0.0f;
		float visibility_range_end = 34.0f;
	};
	struct FakeData {
		enum { FLAG_BASE_TYPE_MASK = 0xFF, FLAG_DYNAMIC_SHADOW_CASTER = (1 << 28), FLAG_STATIC_SHADOW_VIS_HIDDEN = (1 << 29) };
		uint32_t flags = RSE::INSTANCE_MESH;
		FakeInst *instance = nullptr;
	};
	using Log = StaticShadowInvalidationLog;
	FakeScenario sc;
	Log &log = sc.static_shadow_invalidation;
	FakeInst inst;
	FakeData data;
	data.instance = &inst;
	uint8_t *cached = &inst.static_shadow_cached_cascades;
	const DirectionalCascadeCache near_cascade = make_cascade(10.0, -10.0, 10.0, log.version);
	DirectionalCascadeCache elsewhere = make_cascade(110.0, 90.0, 110.0, log.version);
	elsewhere.x_min = 90.0;
	const uint64_t start = log.version;

	CHECK_FALSE(sync_static_shadow_visibility_transition<FakeData, FakeGeom>(data, &sc, true, true, 40.0, 0x00, cached, false));
	CHECK(log.version == start);
	CHECK(*cached == 0x01);

	CHECK_FALSE(sync_static_shadow_visibility_transition<FakeData, FakeGeom>(data, &sc, true, true, 40.0, 0x00, cached, true));
	log.seal_frame();
	CHECK(log.change_since(start, near_cascade, 0) == Log::CHANGE_RANGE_LEFT);
	CHECK(log.change_since(start, near_cascade, 1) == Log::CHANGE_NONE);
	CHECK(log.change_since(start, elsewhere, 0) == Log::CHANGE_NONE);
	CHECK(*cached == 0);

	const uint64_t after_leaving = log.version;
	CHECK_FALSE(sync_static_shadow_visibility_transition<FakeData, FakeGeom>(data, &sc, false, true, 40.0, 0x00, cached, true));
	CHECK((data.flags & FakeData::FLAG_STATIC_SHADOW_VIS_HIDDEN) == 0);
	CHECK(log.version == after_leaving);

	*cached = 0x02;
	CHECK_FALSE(sync_static_shadow_visibility_transition<FakeData, FakeGeom>(data, &sc, true, true, 40.0, 0x00, cached, true));
	log.seal_frame();
	CHECK(log.change_since(after_leaving, near_cascade, 1) == Log::CHANGE_RANGE_LEFT);

	data.flags &= ~uint32_t(FakeData::FLAG_STATIC_SHADOW_VIS_HIDDEN);
	inst.static_shadow_spread_id = 7;
	log.active_spread_id = 7;
	const uint64_t in_spread = log.version;
	CHECK_FALSE(sync_static_shadow_visibility_transition<FakeData, FakeGeom>(data, &sc, true, true, 40.0, 0x00, cached, true));
	log.seal_frame();
	CHECK(log.change_since(in_spread, near_cascade, 3) == Log::CHANGE_RANGE_LEFT);

	CHECK(Log::redraw_interval_ms(Log::CHANGE_RANGE_LEFT, 0, 250) == 250);
	CHECK(Log::redraw_interval_ms(Log::CHANGE_RANGE_LEFT | Log::CHANGE_RANGE_ENTERED, 400, 250) == 400);
	CHECK(Log::redraw_interval_ms(Log::CHANGE_INSERTS | Log::CHANGE_RANGE_LEFT, 100, 250) == 100);
	CHECK(Log::redraw_interval_ms(Log::CHANGE_OTHER | Log::CHANGE_RANGE_LEFT, 100, 250) == 0);
	CHECK(Log::only_added(Log::CHANGE_INSERTS | Log::CHANGE_RANGE_ENTERED));
	CHECK_FALSE(Log::only_added(Log::CHANGE_INSERTS | Log::CHANGE_RANGE_LEFT));
	CHECK_FALSE(Log::only_added(Log::CHANGE_NONE));
}

TEST_CASE("[ShadowCache] Skinned and particle instances without cached cascades do not invalidate static shadows") {
	struct FakeScenario;
	struct FakeInstance {
		RSE::InstanceType base_type = RSE::INSTANCE_MESH;
		int array_index = 0;
		FakeScenario *scenario = nullptr;
		RID skeleton;
		uint8_t static_shadow_cached_cascades = 0;
		uint32_t static_shadow_spread_id = 0;
		AABB transformed_aabb;
		AABB prev_transformed_aabb;
		uint64_t static_shadow_last_mutated_frame = 0;
	};
	struct FakeInstanceData {
		enum {
			FLAG_DYNAMIC_SHADOW_CASTER = (1 << 28),
			FLAG_STATIC_SHADOW_DEP_SEEN = (1 << 30),
		};
		static bool casts_raster_shadow(uint32_t) { return true; }
		uint32_t flags = 0;
		FakeInstance *instance = nullptr;
	};
	struct FakeScenario {
		StaticShadowInvalidationLog static_shadow_invalidation;
		LocalVector<FakeInstanceData> instance_data;
	};

	FakeScenario scenario;
	FakeInstance skinned;
	skinned.scenario = &scenario;
	skinned.skeleton = RID::from_uint64(1);
	FakeInstanceData idata;
	idata.instance = &skinned;
	scenario.instance_data.push_back(idata);

	DirectionalCascadeCache c0 = make_cascade(10.0, -10.0, 10.0, scenario.static_shadow_invalidation.version);

	bump_static_shadow_on_visibility<FakeInstance, FakeInstanceData>(&skinned, true);
	handle_static_shadow_dependency_update<FakeInstance, FakeInstanceData>(&skinned, false, 1);
	invalidate_static_shadow_for_instance<FakeInstanceData>(&scenario, &skinned, true);
	scenario.static_shadow_invalidation.seal_frame();
	CHECK_FALSE(scenario.static_shadow_invalidation.affects_cascade(c0.scenario_static_version, c0));

	FakeInstance particles;
	particles.base_type = RSE::INSTANCE_PARTICLES;
	particles.scenario = &scenario;
	bump_static_shadow_on_visibility<FakeInstance, FakeInstanceData>(&particles, true);
	scenario.static_shadow_invalidation.seal_frame();
	CHECK_FALSE(scenario.static_shadow_invalidation.affects_cascade(c0.scenario_static_version, c0));

	skinned.static_shadow_cached_cascades = 0x01;
	invalidate_static_shadow_for_instance<FakeInstanceData>(&scenario, &skinned, true);
	scenario.static_shadow_invalidation.seal_frame();
	CHECK(scenario.static_shadow_invalidation.affects_cascade(c0.scenario_static_version, c0));

	FakeScenario empty_scenario;
	FakeInstance uncached_empty;
	uncached_empty.scenario = &empty_scenario;
	uncached_empty.transformed_aabb = AABB();
	FakeInstanceData empty_idata;
	empty_idata.instance = &uncached_empty;
	empty_scenario.instance_data.push_back(empty_idata);
	DirectionalCascadeCache c1 = make_cascade(10.0, -10.0, 10.0, empty_scenario.static_shadow_invalidation.version);

	invalidate_static_shadow_for_instance<FakeInstanceData>(&empty_scenario, &uncached_empty, true);
	empty_scenario.static_shadow_invalidation.seal_frame();
	CHECK_FALSE(empty_scenario.static_shadow_invalidation.affects_cascade(c1.scenario_static_version, c1));

	uncached_empty.static_shadow_cached_cascades = 0x01;
	invalidate_static_shadow_for_instance<FakeInstanceData>(&empty_scenario, &uncached_empty, true);
	empty_scenario.static_shadow_invalidation.seal_frame();
	CHECK(empty_scenario.static_shadow_invalidation.affects_cascade(c1.scenario_static_version, c1));
}

} // namespace TestDirectionalShadowStaticCache
