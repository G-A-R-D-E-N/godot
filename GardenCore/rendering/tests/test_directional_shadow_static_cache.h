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
#include "core/math/random_pcg.h"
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
		StaticShadowState shadow_state;
		const StaticShadowState &static_shadow_state() const { return shadow_state; }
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
		StaticShadowState shadow_state;
		const StaticShadowState &static_shadow_state() const { return shadow_state; }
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

	CHECK(static_shadow_settle_frames_for(0, 2000, 1000) == STATIC_SHADOW_SETTLE_FRAMES);
	CHECK(static_shadow_settle_frames_for(2000, 16667, STATIC_SHADOW_SETTLE_FRAMES) == STATIC_SHADOW_SETTLE_FRAMES);
	CHECK(static_shadow_settle_frames_for(2000, 2000, STATIC_SHADOW_SETTLE_FRAMES) == 1000);
	CHECK(static_shadow_settle_frames_for(2000, 14250, 1000) == 985);
	CHECK(static_shadow_settle_frames_for(2000, 0, 1000) == 1000);
	static_shadow_settle_frames = 300;
	CHECK_FALSE(try_promote_settled_dynamic_shadow_caster<FakeInstanceData, FakeGeom>(scenario.instance_data[0], RSE::INSTANCE_MESH, &scenario, 500 + 299, true));
	static_shadow_settle_frames = STATIC_SHADOW_SETTLE_FRAMES;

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
		StaticShadowState shadow_state;
		const StaticShadowState &static_shadow_state() const { return shadow_state; }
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
		StaticShadowState shadow_state;
		const StaticShadowState &static_shadow_state() const { return shadow_state; }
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
		StaticShadowState shadow_state = { 0, 0x01 };
		const StaticShadowState &static_shadow_state() const { return shadow_state; }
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
	uint8_t *cached = &inst.shadow_state.cached_cascades;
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
	inst.shadow_state.spread_id = 7;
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

TEST_CASE("[ShadowCache] A changed box marks every tile it touches and tiles are taken in rectangles of bounded size") {
	const DirectionalCascadeCache cc = make_cascade(80.0, -80.0, 80.0, 1);

	CHECK(cc.get_tiles(AABB(Vector3(-75.0, -75.0, 0.0), Vector3(5.0, 5.0, 5.0))) == 1);
	CHECK(cc.get_tiles(AABB(Vector3(70.0, 70.0, 0.0), Vector3(5.0, 5.0, 5.0))) == uint64_t(1) << 63);
	CHECK(cc.get_tiles(AABB(Vector3(-70.0, -75.0, 0.0), Vector3(20.0, 5.0, 5.0))) == 3);
	CHECK(cc.get_tiles(AABB(Vector3(-75.0, 5.0, 0.0), Vector3(5.0, 5.0, 5.0))) == uint64_t(1) << 32);
	CHECK(cc.get_tiles(AABB(Vector3(-500.0, -500.0, -10.0), Vector3(1000.0, 1000.0, 10.0))) == UINT64_MAX);
	CHECK(cc.get_tiles(AABB(Vector3(200.0, 0.0, 0.0), Vector3(5.0, 5.0, 5.0))) == 0);

	const Rect2i map(Point2i(4096, 0), Size2i(2048, 2048));
	for (const int most : { 1, 3, 8, 64 }) {
		uint64_t tiles = UINT64_MAX ^ (uint64_t(0x3C) << 16);
		uint64_t covered = 0;
		int rounds = 0;
		while (tiles != 0 && rounds < 64) {
			const uint64_t before = tiles;
			const Rect2i part = DirectionalCascadeCache::take_tiles(tiles, most);
			CHECK(part.get_area() >= 1);
			CHECK(part.get_area() <= most);
			uint64_t part_tiles = 0;
			for (int y = part.position.y; y < part.get_end().y; y++) {
				for (int x = part.position.x; x < part.get_end().x; x++) {
					part_tiles |= uint64_t(1) << (y * DirectionalCascadeCache::TILES_PER_SIDE + x);
				}
			}
			CHECK((part_tiles & covered) == 0);
			CHECK((before ^ tiles) == part_tiles);
			CHECK(map.encloses(DirectionalCascadeCache::get_tile_pixels(part, map)));
			covered |= part_tiles;
			rounds++;
		}
		CHECK(tiles == 0);
		CHECK(covered == (UINT64_MAX ^ (uint64_t(0x3C) << 16)));
	}
	CHECK(DirectionalCascadeCache::get_tile_pixels(Rect2i(2, 1, 3, 1), map) == Rect2i(4608, 256, 768, 256));

	const Vector<Plane> planes = cc.build_tile_planes(Rect2i(2, 1, 1, 1));
	const auto inside = [&](const Vector3 &p_point) {
		for (const Plane &plane : planes) {
			if (plane.is_point_over(p_point)) {
				return false;
			}
		}
		return true;
	};
	CHECK(inside(Vector3(-30.0, -50.0, 0.0)));
	CHECK(inside(Vector3(-39.9, -59.9, 0.0)));
	CHECK_FALSE(inside(Vector3(-50.0, -50.0, 0.0)));
	CHECK_FALSE(inside(Vector3(-30.0, -30.0, 0.0)));
}

TEST_CASE("[ShadowCache] Only the tiles of the shown map that differ from the kept map are copied") {
	const real_t half = 80.0;
	DirectionalCascadeCache cc = make_cascade(half, -100.0, 100.0, 1);
	Projection camera;
	camera.set_orthogonal(-half, half, -half, half, 0.0, 200.0);
	const Transform3D to_light = Transform3D(Basis(), Vector3(0.0, 0.0, 100.0)).affine_inverse();
	const AABB boxes[] = {
		AABB(Vector3(-70.0, -75.0, 0.0), Vector3(20.0, 5.0, 5.0)),
		AABB(Vector3(-75.0, 5.0, 0.0), Vector3(5.0, 5.0, 5.0)),
		AABB(Vector3(33.0, -41.0, -10.0), Vector3(30.0, 12.0, 3.0)),
		AABB(Vector3(-500.0, -500.0, -10.0), Vector3(1000.0, 1000.0, 10.0)),
		AABB(Vector3(200.0, 0.0, 0.0), Vector3(5.0, 5.0, 5.0)),
	};
	for (const AABB &box : boxes) {
		CHECK(DirectionalShadowLiveTiles::get_box_tiles(camera, to_light, box, 0.0) == cc.get_tiles(box));
	}
	CHECK(DirectionalShadowLiveTiles::get_box_tiles(camera, to_light, AABB(Vector3(-79.0, -79.0, 0.0), Vector3(17.0, 1.0, 1.0)), 0.25) == 3);
	CHECK(DirectionalShadowLiveTiles::get_box_tiles(camera, to_light, AABB(Vector3(NAN, 0.0, 0.0), Vector3(1.0, 1.0, 1.0)), 0.25) == UINT64_MAX);
	CHECK(DirectionalShadowLiveTiles::get_enclosing_rect(0) == Rect2i());
	Projection near_camera;
	near_camera.set_orthogonal(-10.0, 10.0, -10.0, 10.0, 0.0, 100.0);
	CHECK(DirectionalShadowLiveTiles::get_vertex_margin(near_camera) == doctest::Approx(1.25));
	Projection far_camera;
	far_camera.set_orthogonal(-240.0, 240.0, -240.0, 240.0, 0.0, 100.0);
	CHECK(DirectionalShadowLiveTiles::get_vertex_margin(far_camera) == doctest::Approx(0.35));
	CHECK(DirectionalShadowLiveTiles::get_enclosing_rect((uint64_t(1) << 9) | (uint64_t(1) << 30)) == Rect2i(1, 1, 6, 3));

	DirectionalShadowLiveTiles live;
	for (int i = 0; i < DirectionalShadowLiveTiles::CASCADES; i++) {
		CHECK(live.take(i) == UINT64_MAX);
	}
	int whole = 0;
	for (int i = 0; i < 128; i++) {
		live.stale[2] = 5;
		const uint64_t tiles = live.take(2);
		CHECK((tiles == 5 || tiles == UINT64_MAX));
		CHECK(live.stale[2] == 0);
		whole += tiles == UINT64_MAX ? 1 : 0;
	}
	CHECK(whole == 2);
	live.mark_all();
	CHECK(live.take(1) == UINT64_MAX);

	struct Pass {
		Rect2i rect;
		Rect2i viewport;
		uint64_t copy_tiles = UINT64_MAX;
	};
	Pass pass;
	pass.rect = Rect2i(1024, 0, 1024, 1024);
	LocalVector<Rect2i> parts;
	add_shadow_copy_parts(pass, parts);
	CHECK(parts.size() == 1);
	CHECK(parts[0] == pass.rect);
	parts.clear();
	pass.viewport = pass.rect;
	pass.rect = Rect2i(1024, 0, 128, 128);
	pass.copy_tiles = 0;
	add_shadow_copy_parts(pass, parts);
	CHECK(parts.is_empty());
	pass.copy_tiles = (uint64_t(3) << 9) | (uint64_t(1) << 63);
	add_shadow_copy_parts(pass, parts);
	CHECK(parts.size() == 2);
	CHECK(parts[0] == Rect2i(1024 + 128, 128, 256, 128));
	CHECK(parts[1] == Rect2i(1024 + 7 * 128, 7 * 128, 128, 128));
	parts.clear();
	pass.viewport = Rect2i(4, 0, 4, 4);
	pass.copy_tiles = UINT64_MAX >> 1;
	add_shadow_copy_parts(pass, parts);
	CHECK(!parts.is_empty());
	for (const Rect2i &part : parts) {
		CHECK(part.has_area());
	}
}

TEST_CASE("[ShadowCache] A change redraws only its own tiles, a new caster is added without clearing") {
	struct FakeCascade {
		Vector<Plane> frustum;
		Projection projection;
		Transform3D transform;
		real_t zfar = 0;
		real_t split = 0;
		real_t shadow_texel_size = 0;
		real_t bias_scale = 0;
		real_t range_begin = 0;
		real_t short_by = 0;
		Vector2 uv_scale;
		bool static_cache_hit = false;
		bool static_cache_rebuild = false;
		bool static_cache_append = false;
		Rect2i static_cache_tiles;
		Vector<Plane> static_cache_tile_frustum;
	};
	struct FakeLight {
		RID instance;
		DirectionalCascadeCache cascade_cache[4];
		DirectionalShadowSpreadRedraw spread_redraw;
	};
	struct FakeStorage {
		uint64_t directional_shadow_get_static_atlas_generation() { return 0; }
		RID directional_shadow_get_static_atlas_owner() { return RID(); }
		bool directional_shadow_claim_static_atlas(RID, RID, RSE::LightDirectionalShadowMode, uint32_t, uint32_t, uint64_t) { return true; }
	};
	StaticShadowInvalidationLog log;
	FakeLight light;
	FakeStorage storage;
	light.cascade_cache[0] = make_cascade(10.0, -80.0, 80.0, log.version);
	light.cascade_cache[1] = make_cascade(80.0, -80.0, 80.0, log.version);
	FakeCascade cascades[2];

	const auto draw_frame = [&](real_t p_camera_x = 0.0) {
		log.seal_frame();
		DirectionalShadowLightCacheSession session(DirectionalShadowCacheContext(), DirectionalShadowSessionKey(), &light, &storage);
		session.active = true;
		session.tiles_per_frame = 4;
		session.invalidation = &log;
		session.scenario_version = log.version;
		session.caches = light.cascade_cache;
		session.spread = &light.spread_redraw;
		bool hit = true;
		for (int i = 0; i < 2; i++) {
			DirectionalCascadeHitQuery query;
			query.split_idx = i;
			query.x_min = query.y_min = query.z_min = -1.0;
			query.x_max = query.y_max = query.z_max = 1.0;
			query.x_min += p_camera_x;
			query.x_max += p_camera_x;
			cascades[i] = FakeCascade();
			hit = session.try_hit(query, cascades[i]) && hit;
		}
		return hit;
	};
	const auto count_tiles = [&](int p_cascade, int p_frames) {
		int tiles = 0;
		for (int i = 0; i < p_frames; i++) {
			CHECK(draw_frame());
			CHECK(cascades[p_cascade].static_cache_tiles.get_area() <= 4);
			CHECK(cascades[0].static_cache_tiles.get_area() * cascades[1].static_cache_tiles.get_area() == 0);
			tiles += cascades[p_cascade].static_cache_tiles.get_area();
		}
		return tiles;
	};

	CHECK(draw_frame());
	CHECK(cascades[1].static_cache_hit);
	CHECK_FALSE(cascades[1].static_cache_append);
	CHECK_FALSE(cascades[1].static_cache_tiles.has_area());

	log.invalidate_aabb(AABB(Vector3(45.0, 45.0, 0.0), Vector3(20.0, 5.0, 5.0)));
	CHECK(count_tiles(1, 20) == 2);
	CHECK(count_tiles(1, 20) == 0);

	log.invalidate_aabb(AABB(Vector3(45.0, 45.0, 0.0), Vector3(5.0, 5.0, 5.0)), 0xFF, true);
	int appended = 0;
	for (int i = 0; i < 20; i++) {
		CHECK(draw_frame());
		CHECK_FALSE(cascades[1].static_cache_tiles.has_area());
		appended += cascades[1].static_cache_append ? 1 : 0;
	}
	CHECK(appended == 1);

	log.invalidate_all();
	int tiles[2] = {};
	for (int i = 0; i < 80; i++) {
		CHECK(draw_frame());
		for (int j = 0; j < 2; j++) {
			tiles[j] += cascades[j].static_cache_tiles.get_area();
		}
	}
	CHECK(tiles[0] == 64);
	CHECK(tiles[1] == 64);
	CHECK_FALSE(light.cascade_cache[0].has_waiting_parts());
	CHECK_FALSE(light.cascade_cache[1].has_waiting_parts());

	CHECK_FALSE(draw_frame(20.0));
}

TEST_CASE("[ShadowCache] Splits that always have waiting parts take turns, and one that cannot draw does not stop the others") {
	struct FakeLight {
		RID instance;
		DirectionalCascadeCache cascade_cache[4];
		DirectionalShadowSpreadRedraw spread_redraw;
	};
	struct FakeStorage {
		uint64_t directional_shadow_get_static_atlas_generation() { return 0; }
		RID directional_shadow_get_static_atlas_owner() { return RID(); }
		bool directional_shadow_claim_static_atlas(RID, RID, RSE::LightDirectionalShadowMode, uint32_t, uint32_t, uint64_t) { return true; }
	};
	FakeLight light;
	FakeStorage storage;
	for (DirectionalCascadeCache &cache : light.cascade_cache) {
		cache.valid = true;
		cache.changed_tiles = UINT64_MAX;
	}
	int drawn[4] = {};
	const auto draw_frames = [&](int p_frames, int p_blocked_split) {
		for (int &count : drawn) {
			count = 0;
		}
		for (int frame = 0; frame < p_frames; frame++) {
			DirectionalShadowLightCacheSession session(DirectionalShadowCacheContext(), DirectionalShadowSessionKey(), &light, &storage);
			session.shadow_mode = RSE::LIGHT_DIRECTIONAL_SHADOW_PARALLEL_4_SPLITS;
			session.caches = light.cascade_cache;
			session.spread = &light.spread_redraw;
			for (int split = 0; split < 4; split++) {
				if (split != p_blocked_split && light.cascade_cache[split].has_waiting_parts() && session.may_draw_part(split)) {
					session.part_drawn = true;
					light.spread_redraw.last_part = split;
					drawn[split]++;
				}
			}
			CHECK(session.part_drawn);
		}
	};
	draw_frames(40, -1);
	for (int split = 0; split < 4; split++) {
		CHECK(drawn[split] == 10);
	}
	draw_frames(30, 1);
	CHECK(drawn[0] == 10);
	CHECK(drawn[2] == 10);
	CHECK(drawn[3] == 10);
	light.cascade_cache[0].changed_tiles = 0;
	light.cascade_cache[1].changed_tiles = 0;
	light.cascade_cache[2].changed_tiles = 0;
	draw_frames(10, -1);
	CHECK(drawn[3] == 10);
}

TEST_CASE("[ShadowCache] Zones around the camera stay valid when the light turns far from the origin") {
	const Vector3 camera(1600.0, 0.0, 1600.0);
	const real_t reach = 11.5;
	const real_t size = reach + DirectionalCascadeCache::get_round_slack(reach);
	DirectionalCascadeStoreArgs drawn;
	drawn.light_basis = Basis::from_euler(Vector3(-0.8, 0.3, 0.0));
	drawn.x_min = drawn.light_basis.get_column(0).dot(camera) - size;
	drawn.x_max = drawn.x_min + size * 2.0;
	drawn.y_min = drawn.light_basis.get_column(1).dot(camera) - size;
	drawn.y_max = drawn.y_min + size * 2.0;
	drawn.z_min_cam = drawn.light_basis.get_column(2).dot(camera) - size;
	drawn.z_max = drawn.z_min_cam + size * 2.0;
	DirectionalCascadeCache cache;
	cache.store(drawn);

	DirectionalCascadeMatchArgs args;
	args.light_basis = Basis::from_euler(Vector3(-0.8, 0.3 + Math::deg_to_rad(0.2), 0.0));
	args.center = camera;
	args.reach = reach;
	args.x_min = args.light_basis.get_column(0).dot(camera) - reach;
	args.x_max = args.x_min + reach * 2.0;
	args.y_min = args.light_basis.get_column(1).dot(camera) - reach;
	args.y_max = args.y_min + reach * 2.0;
	args.z_min = args.light_basis.get_column(2).dot(camera) - reach;
	args.z_max = args.z_min + reach * 2.0;
	CHECK(cache.matches(args));
	args.reach = 0.0;
	CHECK_FALSE(cache.matches(args));

	args.reach = reach;
	args.center = camera + Vector3(4.0, 0.0, 0.0);
	CHECK_FALSE(cache.matches(args));
	args.redraw_can_wait = true;
	CHECK(cache.matches(args));
	args.center = camera + Vector3(20.0, 0.0, 0.0);
	CHECK_FALSE(cache.matches(args));
}

TEST_CASE("[ShadowCache] A cached cascade is redrawn when the light outgrows its footprint") {
	DirectionalCascadeStoreArgs drawn;
	drawn.x_max = 10.0;
	drawn.y_max = 10.0;
	drawn.z_max = 10.0;
	drawn.soft_angle = DirectionalCascadeCache::get_covered_soft_angle(0.53);
	drawn.pancake_size = 20.0;
	DirectionalCascadeCache cache;
	cache.store(drawn);

	DirectionalCascadeMatchArgs args;
	args.x_max = 5.0;
	args.y_max = 5.0;
	args.z_max = 5.0;
	args.soft_angle = 0.53;
	args.pancake_size = 20.0;
	CHECK(cache.matches(args));
	args.soft_angle = 0.75;
	CHECK(cache.matches(args));
	args.soft_angle = 0.3;
	CHECK(cache.matches(args));
	args.soft_angle = 0.8;
	CHECK_FALSE(cache.matches(args));
	CHECK(String(cache.mismatch_reason(args)) == "light_shape");
	args.soft_angle = 0.53;
	args.pancake_size = 30.0;
	CHECK_FALSE(cache.matches(args));
	CHECK(DirectionalCascadeCache::get_covered_soft_angle(0.0) == real_t(0.0));
}

TEST_CASE("[ShadowCache] A spread redraw takes as many frames as its casters need") {
	DirectionalShadowSpreadRedraw spread;
	CHECK(spread.get_slice_count_for_casters(3, 2500, 24) == 24);
	spread.casters[3] = 60000;
	spread.casters[0] = 300;
	CHECK(spread.get_slice_count_for_casters(3, 2500, 24) == 24);
	CHECK(spread.get_slice_count_for_casters(0, 2500, 24) == 1);
	CHECK(spread.get_slice_count_for_casters(3, 0, 8) == 8);
	CHECK(spread.get_slice_count_for_casters(3, 1, 24) == DirectionalShadowSpreadRedraw::MAX_SLICES);
	spread.wants = 0b0001;
	spread.wanted = 0b1001;
	spread.last_cascade = 0;
	CHECK_FALSE(spread.is_next(0));
	CHECK(spread.is_next(3));
	spread.last_cascade = 3;
	CHECK(spread.is_next(0));
}

TEST_CASE("[ShadowCache] One limit holds for slices, changed tiles and added casters") {
	DirectionalShadowSpreadRedraw spread;
	spread.casters[3] = 90000;
	CHECK(spread.get_slice_count_for_casters(3, 900, 24, DirectionalShadowSpreadRedraw::MAX_LIMITED_SLICES) == 100);

	int objects[64] = {};
	uint32_t found[10] = {};
	for (int &object : objects) {
		CHECK(DirectionalShadowSpreadRedraw::get_slice(7, &object, 10, false) == 7);
		const uint32_t slice = DirectionalShadowSpreadRedraw::get_slice(7, &object, 10, true);
		REQUIRE(slice < 10);
		CHECK(DirectionalShadowSpreadRedraw::get_slice(7, &object, 10, true) == slice);
		found[slice]++;
	}
	CHECK(found[7] < 64);
	CHECK(DirectionalShadowSpreadRedraw::get_slice(7, objects, 1, true) == 0);

	uint64_t tiles = UINT64_MAX;
	CHECK(spread.take_tiles(3, tiles, 8, 900) == Rect2i(0, 0, 1, 1));
	spread.note_tiles(3, Rect2i(0, 0, 8, 8), 6400);
	CHECK(spread.take_tiles(3, tiles, 8, 300) == Rect2i(1, 0, 2, 1));
	tiles = UINT64_MAX;
	CHECK(spread.take_tiles(3, tiles, 8, 900) == Rect2i(0, 0, 8, 1));
	CHECK(spread.take_tiles(3, tiles, 64, 1700) == Rect2i(0, 1, 8, 2));
	CHECK(tiles == (UINT64_MAX << 24));

	struct FakeCascade {
		bool static_cache_hit = true;
		bool static_cache_rebuild = false;
		bool static_cache_append = true;
	} cascade;
	LocalVector<int *> kept;
	LocalVector<int *> live;
	bool mesh_visible = false;
	uint32_t splits_left = 0;
	bool stays_live = false;
	uint8_t masks[4] = {};
	const auto add = [&](int p_index) {
		route_directional_shadow_caster(cascade, false, DirectionalShadowRouteTarget<LocalVector<int *>, int *>{ &kept, &live, &objects[p_index], &mesh_visible, 2, &splits_left, stays_live }, []() { return true; }, []() { return true; }, &masks[p_index], uint8_t(4));
	};
	add(0);
	add(1);
	CHECK(splits_left == 0);
	add(2);
	CHECK(kept.size() == 2);
	CHECK(live.size() == 0);
	stays_live = true;
	add(2);
	CHECK(kept.size() == 2);
	CHECK(live.size() == 1);
	stays_live = false;
	CHECK(masks[1] == 4);
	CHECK(masks[2] == 0);
	CHECK(splits_left == 4);
	cascade.static_cache_hit = false;
	cascade.static_cache_append = false;
	cascade.static_cache_rebuild = true;
	add(3);
	CHECK(kept.size() == 3);
	CHECK(masks[3] == 4);
}

TEST_CASE("[ShadowCache] A spread redraw takes more frames when frames are short and never fewer than the set number") {
	DirectionalShadowSpreadRedraw spread;
	CHECK(spread.get_slice_count(8, 60) == 8);
	uint64_t now = 1000;
	const auto run_frames = [&](uint64_t p_frame_usec) {
		for (int i = 0; i < 100; i++) {
			spread.note_frame(now);
			now += p_frame_usec;
		}
	};
	run_frames(2500);
	CHECK(spread.get_slice_count(8, 60) == 24);
	CHECK(spread.get_slice_count(8, 0) == 8);
	run_frames(16000);
	CHECK(spread.get_slice_count(8, 60) == 8);
	run_frames(500);
	CHECK(spread.get_slice_count(8, 60) == DirectionalShadowSpreadRedraw::MAX_SLICES);
	now += 5000000;
	spread.note_frame(now);
	CHECK(spread.frame_usec <= DirectionalShadowSpreadRedraw::LONGEST_FRAME_USEC);
}

TEST_CASE("[ShadowCache] Skinned and particle instances without cached cascades do not invalidate static shadows") {
	struct FakeScenario;
	struct FakeInstance {
		RSE::InstanceType base_type = RSE::INSTANCE_MESH;
		int array_index = 0;
		FakeScenario *scenario = nullptr;
		RID skeleton;
		StaticShadowState shadow_state;
		const StaticShadowState &static_shadow_state() const { return shadow_state; }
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

	skinned.shadow_state.cached_cascades = 0x01;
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

	uncached_empty.shadow_state.cached_cascades = 0x01;
	invalidate_static_shadow_for_instance<FakeInstanceData>(&empty_scenario, &uncached_empty, true);
	empty_scenario.static_shadow_invalidation.seal_frame();
	CHECK(empty_scenario.static_shadow_invalidation.affects_cascade(c1.scenario_static_version, c1));
}

TEST_CASE("[ShadowCache] A small second view does not take the kept shadow of a large one") {
	const RID world_sun = RID::from_uint64(1);
	const RID world_view = RID::from_uint64(2);
	const RID small_sun = RID::from_uint64(3);
	const RID small_view = RID::from_uint64(4);
	const RSE::LightDirectionalShadowMode splits = RSE::LIGHT_DIRECTIONAL_SHADOW_PARALLEL_4_SPLITS;
	DirectionalShadowStaticAtlas atlas;

	CHECK(atlas.claim(small_sun, small_view, splits, 3, 20, 260000, 1));
	CHECK(atlas.claim(world_sun, world_view, splits, 1, 80000, 2000000, 1));
	const uint64_t kept = atlas.generation;
	for (uint64_t frame = 2; frame < 200; frame++) {
		CHECK_FALSE(atlas.claim(small_sun, small_view, splits, 3, 20, 260000, frame));
		CHECK(atlas.claim(world_sun, world_view, splits, 1, 80000, 2000000, frame));
	}
	CHECK(atlas.generation == kept);
	CHECK(atlas.owner == world_sun);

	CHECK(atlas.claim(world_sun, world_view, splits, 2, 80000, 2000000, 200));
	CHECK(atlas.generation == kept + 1);

	CHECK(atlas.claim(small_sun, world_view, splits, 2, 80000, 2000000, 201));
	CHECK(atlas.generation == kept + 2);

	CHECK_FALSE(atlas.claim(small_sun, small_view, splits, 3, 20, 260000, 201 + DirectionalShadowStaticAtlas::OWNER_KEEPS_FRAMES));
	CHECK(atlas.claim(small_sun, small_view, splits, 3, 20, 260000, 202 + DirectionalShadowStaticAtlas::OWNER_KEEPS_FRAMES));
	CHECK(atlas.owner_viewport == small_view);
}

TEST_CASE("[ShadowCache] The largest view of one world gets the kept shadow, whoever asks first") {
	const RID sun = RID::from_uint64(1);
	const RID large_view = RID::from_uint64(2);
	const RID small_view = RID::from_uint64(3);
	const RSE::LightDirectionalShadowMode splits = RSE::LIGHT_DIRECTIONAL_SHADOW_PARALLEL_4_SPLITS;
	DirectionalShadowStaticAtlas atlas;

	const uint64_t taken_at = DirectionalShadowStaticAtlas::STEADY_FRAMES;
	for (uint64_t frame = 1; frame <= taken_at; frame++) {
		CHECK(atlas.claim(sun, small_view, splits, 1, 80000, 260000, frame));
		CHECK(atlas.claim(sun, large_view, splits, 1, 80000, 2000000, frame) == (frame == taken_at));
	}
	const uint64_t kept = atlas.generation;
	for (uint64_t frame = taken_at + 1; frame < 100; frame++) {
		CHECK_FALSE(atlas.claim(sun, small_view, splits, 1, 80000, 260000, frame));
		CHECK(atlas.claim(sun, large_view, splits, 1, 80000, 2000000, frame));
	}
	CHECK(atlas.generation == kept);

	CHECK(atlas.claim(sun, large_view, RSE::LIGHT_DIRECTIONAL_SHADOW_PARALLEL_2_SPLITS, 1, 80000, 2000000, 100));
	CHECK(atlas.generation == kept + 1);
}

TEST_CASE("[ShadowCache] A large view that draws only now and then leaves the kept shadow where it is") {
	const RID sun = RID::from_uint64(1);
	const RID main_view = RID::from_uint64(2);
	const RID photo = RID::from_uint64(3);
	const RSE::LightDirectionalShadowMode splits = RSE::LIGHT_DIRECTIONAL_SHADOW_PARALLEL_4_SPLITS;
	DirectionalShadowStaticAtlas atlas;

	CHECK(atlas.claim(sun, main_view, splits, 1, 80000, 900000, 1));
	const uint64_t kept = atlas.generation;
	for (uint64_t frame = 2; frame < 200; frame++) {
		if (frame % 10 < 2) {
			CHECK_FALSE(atlas.claim(sun, photo, splits, 1, 80000, 4000000, frame));
		}
		CHECK(atlas.claim(sun, main_view, splits, 1, 80000, 900000, frame));
	}
	CHECK(atlas.generation == kept);
}

TEST_CASE("[ShadowCache] Stopping the spread redraw of one sun leaves that of another sun alone") {
	StaticShadowInvalidationLog log;
	DirectionalShadowSpreadRedraw first;
	first.id = 1;
	first.cascade = 0;
	DirectionalShadowSpreadRedraw second;
	second.id = 2;
	second.cascade = 0;
	log.active_spread_id = second.id;
	first.cancel(&log);
	CHECK(first.cascade == -1);
	CHECK(log.active_spread_id == second.id);
	second.cancel(&log);
	CHECK(log.active_spread_id == 0);
}

TEST_CASE("[ShadowCache] Far splits rest between two turns and take turns") {
	DirectionalShadowLiveTiles live;
	int draws[DirectionalShadowLiveTiles::CASCADES] = {};
	int together = 0;
	for (uint64_t usec = 0; usec < 80000; usec += 2000) {
		int far_draws = 0;
		for (int i = 0; i < DirectionalShadowLiveTiles::CASCADES; i++) {
			if (!live.rests(i, 2, usec, 8000)) {
				live.take(i);
				draws[i]++;
				far_draws += i >= 2 ? 1 : 0;
			}
		}
		together += usec > 0 && far_draws == 2 ? 1 : 0;
	}
	CHECK(draws[0] == 40);
	CHECK(draws[1] == 40);
	CHECK(draws[2] == 10);
	CHECK(draws[3] == 11);
	CHECK(together == 0);

	CHECK(live.rests(2, 2, 78000, 8000));
	live.mark_all();
	CHECK_FALSE(live.rests(2, 2, 78000, 8000));
	live.take(2);
	CHECK(live.rests(2, 2, 78000, 8000));
	CHECK_FALSE(live.rests(2, 2, 78000, 0));
	int slow_rests = 0;
	for (uint64_t usec = 100000; usec < 400000; usec += 10000) {
		slow_rests += live.rests(2, 2, usec, 8000) ? 1 : 0;
	}
	CHECK(slow_rests == 0);
}

TEST_CASE("[ShadowCache] The store of covered tiles always gives back the still shadow") {
	typedef DirectionalShadowTileStore Store;
	struct Tile {
		int still = 0;
		bool has_mover = false;
	};
	const int tile_pixels = 4;
	const int zone_pixels = tile_pixels * Store::SIDE;
	const Rect2i zones[Store::CASCADES] = {
		Rect2i(0, 0, zone_pixels, zone_pixels),
		Rect2i(zone_pixels, 0, zone_pixels, zone_pixels),
		Rect2i(0, zone_pixels, zone_pixels, zone_pixels),
		Rect2i(zone_pixels, zone_pixels, zone_pixels, zone_pixels),
	};
	const int map_side = Store::SIDE * 2;
	LocalVector<Tile> map;
	map.resize(map_side * map_side);
	LocalVector<int> wanted;
	wanted.resize(map.size());
	LocalVector<int> kept;
	const auto map_index = [&](const Point2i &p_pixel) { return p_pixel.y / tile_pixels * map_side + p_pixel.x / tile_pixels; };
	const auto kept_index = [&](const Point2i &p_pixel) { return p_pixel.y / tile_pixels * Store::SLOTS_PER_ROW + p_pixel.x / tile_pixels; };

	Store store;
	store.slot_size = Size2i(tile_pixels, tile_pixels);
	RandomPCG random(1234);
	const auto below = [&](int p_end) { return int(random.rand() % uint32_t(p_end)); };
	int version = 1;
	int wrong_shown = 0;
	int wrong_saved = 0;
	int wrong_kept = 0;
	uint32_t most_slots = 0;
	int times_smaller = 0;
	for (uint32_t i = 0; i < map.size(); i++) {
		map[i].still = wanted[i] = version;
	}
	for (int frame = 0; frame < 4000; frame++) {
		KeptShadowTiles tiles[Store::CASCADES];
		const uint32_t fewer_slots = Store::get_slot_count_for(store.get_used_slots());
		if (below(4) == 0 && fewer_slots < store.slot_count) {
			Store::Copies moves;
			const uint32_t used = store.get_used_slots();
			store.move_together(fewer_slots, moves);
			LocalVector<int> moved;
			moved.resize(fewer_slots);
			for (uint32_t i = 0; i < moves.from.size(); i++) {
				moved[kept_index(moves.to[i])] = kept[kept_index(moves.from[i].position)];
			}
			kept = moved;
			times_smaller += store.get_used_slots() == used && store.slot_count == fewer_slots ? 1 : 0;
		}
		for (int c = 0; c < Store::CASCADES; c++) {
			tiles[c].cascade = c;
			tiles[c].drawn_whole = below(20) == 0;
			tiles[c].drawn_parts = below(8) == 0;
			const int kind = below(40);
			if (kind == 0 || frame == 2000) {
				tiles[c].covered = UINT64_MAX;
			} else if (kind < 34 && frame < 3990) {
				const Point2i at(below(Store::SIDE), below(Store::SIDE));
				const Size2i size(1 + below(Store::SIDE - at.x), 1 + below(Store::SIDE - at.y));
				tiles[c].covered = DirectionalShadowLiveTiles::get_rect_tiles(Rect2i(at, size));
				if (kind < 17) {
					tiles[c].covered &= (uint64_t(random.rand()) << 32) | random.rand();
				}
			}
			if (frame >= 3990) {
				tiles[c].covered = 0;
			}
			const uint32_t needed = store.begin(tiles[c], zones[c]);
			if (needed > store.slot_count) {
				store.add_slots(Store::get_slot_count_for(needed));
				kept.resize(store.slot_count);
			}
			store.finish(tiles[c]);
		}
		most_slots = MAX(most_slots, store.slot_count);
		for (uint32_t i = 0; i < store.restore.from.size(); i++) {
			map[map_index(store.restore.to[i])] = Tile{ kept[kept_index(store.restore.from[i].position)], false };
		}
		store.restore.clear();
		for (int c = 0; c < Store::CASCADES; c++) {
			for (int i = 0; i < Store::TILES; i++) {
				const int index = map_index(Store::get_tile_pixels(i, zones[c]).position);
				if (tiles[c].drawn_whole) {
					map[index] = Tile{ ++version, false };
					wanted[index] = version;
				}
				if (tiles[c].drawn_parts && below(6) == 0) {
					map[index].still = wanted[index] = ++version;
				}
				wrong_shown += map[index].has_mover || map[index].still != wanted[index] ? 1 : 0;
			}
		}
		for (uint32_t i = 0; i < store.save.from.size(); i++) {
			const Tile &tile = map[map_index(store.save.from[i].position)];
			wrong_saved += tile.has_mover ? 1 : 0;
			kept[kept_index(store.save.to[i])] = tile.still;
		}
		store.save.clear();
		for (int c = 0; c < Store::CASCADES; c++) {
			for (int i = 0; i < Store::TILES; i++) {
				const bool covered = (tiles[c].covered & (uint64_t(1) << i)) != 0;
				const int index = map_index(Store::get_tile_pixels(i, zones[c]).position);
				map[index].has_mover = covered;
				wrong_kept += covered != ((store.held[c] & (uint64_t(1) << i)) != 0) || (covered && kept[store.slots[c][i]] != wanted[index]) ? 1 : 0;
			}
		}
	}
	CHECK(wrong_shown == 0);
	CHECK(wrong_saved == 0);
	CHECK(wrong_kept == 0);
	CHECK(most_slots == uint32_t(Store::TILES * Store::CASCADES));
	CHECK(store.get_used_slots() == 0);
	CHECK(store.get_map_size(Store::LEAST_SLOTS) == Size2i(zone_pixels * 2, zone_pixels / 2));
	CHECK(store.get_map_size(most_slots) == Size2i(zone_pixels * 2, zone_pixels * 2));

	CHECK(times_smaller > 20);
	store.clear();
	store.add_slots(most_slots);
	store.free_slots.resize(most_slots - 112);
	int too_early = 0;
	for (uint32_t i = 0; i < Store::FRAMES_UNTIL_SMALLER; i++) {
		too_early += store.get_smaller_slot_count() != most_slots ? 1 : 0;
	}
	CHECK(too_early == 0);
	CHECK(store.get_smaller_slot_count() == most_slots / 2);
	store.free_slots.resize(most_slots - 113);
	for (uint32_t i = 0; i < Store::FRAMES_UNTIL_SMALLER * 2; i++) {
		too_early += store.get_smaller_slot_count() != most_slots ? 1 : 0;
	}
	CHECK(too_early == 0);
	store.clear();
	store.add_slots(Store::LEAST_SLOTS_LEFT);
	for (uint32_t i = 0; i < Store::FRAMES_UNTIL_SMALLER * 2; i++) {
		too_early += store.get_smaller_slot_count() != Store::LEAST_SLOTS_LEFT ? 1 : 0;
	}
	CHECK(too_early == 0);
}

TEST_CASE("[ShadowCache] A layer change matters only where a camera with shadows decides differently") {
	constexpr uint32_t EVERY = 0xFFFFFFFF;
	constexpr uint32_t SHELTER = 1u << 20;
	constexpr uint32_t GRASS = 1u << 8;
	ShadowCameraLayers cameras;
	CHECK(cameras.same_shadow(1, SHELTER, EVERY));

	cameras.note(0xFFFFF);
	cameras.note(0xFFFFF);
	CHECK(cameras.seen.size() == 1);
	CHECK(cameras.same_shadow(1, 1 | SHELTER, EVERY));
	CHECK(cameras.same_shadow(1, 1 | GRASS, ~GRASS));
	CHECK(cameras.same_shadow(1, GRASS, EVERY));
	CHECK_FALSE(cameras.same_shadow(1, GRASS, ~GRASS));
	CHECK_FALSE(cameras.same_shadow(1, SHELTER, EVERY));
	CHECK_FALSE(cameras.same_shadow(SHELTER, 1 | SHELTER, EVERY));

	cameras.note(SHELTER);
	CHECK_FALSE(cameras.same_shadow(1, 1 | SHELTER, EVERY));
	CHECK(cameras.same_shadow(1, 1 | SHELTER, ~SHELTER));

	for (uint32_t i = 0; i < ShadowCameraLayers::MOST; i++) {
		cameras.note(i + 1);
	}
	CHECK(cameras.too_many);
	CHECK(cameras.seen.size() == ShadowCameraLayers::MOST);
	CHECK_FALSE(cameras.same_shadow(1, 1 | GRASS, EVERY));
	CHECK(cameras.same_shadow(1, 1 | GRASS, ~GRASS));
}

} // namespace TestDirectionalShadowStaticCache
