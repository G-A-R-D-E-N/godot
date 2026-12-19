/**************************************************************************/
/*  test_ray_scene_cast.h                                                 */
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

#include "tests/test_macros.h"

#ifdef RD_ENABLED

#include "GardenCore/rendering/gi_stack/ray_scene.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"

namespace TestRaySceneCast {

using RendererRD::RayScene;

constexpr RSE::ShadowCastingSetting SETTINGS[] = {
	RSE::SHADOW_CASTING_SETTING_ON,
	RSE::SHADOW_CASTING_SETTING_OFF,
	RSE::SHADOW_CASTING_SETTING_DOUBLE_SIDED,
	RSE::SHADOW_CASTING_SETTING_SHADOWS_ONLY,
};

bool stops(uint32_t p_flags, bool p_shadow_ray) {
	const uint32_t skip_mask = RayScene::MATERIAL_FLAG_SKIP | (p_shadow_ray ? RayScene::MATERIAL_FLAG_SHADOW_PASS : RayScene::MATERIAL_FLAG_SHADOW_ONLY);
	return (p_flags & skip_mask) == 0;
}

TEST_CASE("[RayScene] Cast setting flag known answers") {
	CHECK(RayScene::shadow_cast_flags(RSE::SHADOW_CASTING_SETTING_ON) == 0);
	CHECK(RayScene::shadow_cast_flags(RSE::SHADOW_CASTING_SETTING_DOUBLE_SIDED) == RayScene::MATERIAL_FLAG_SHADOW_TWO_SIDED);
	CHECK(RayScene::shadow_cast_flags(RSE::SHADOW_CASTING_SETTING_OFF) == RayScene::MATERIAL_FLAG_SHADOW_PASS);
	CHECK(RayScene::shadow_cast_flags(RSE::SHADOW_CASTING_SETTING_SHADOWS_ONLY) == RayScene::MATERIAL_FLAG_SHADOW_ONLY);
	CHECK(RayScene::shadow_cast_flags(RSE::SHADOW_CASTING_SETTING_ON, true) == 0);
	CHECK(RayScene::shadow_cast_flags(RSE::SHADOW_CASTING_SETTING_DOUBLE_SIDED, true) == RayScene::MATERIAL_FLAG_SHADOW_TWO_SIDED);
	CHECK(RayScene::shadow_cast_flags(RSE::SHADOW_CASTING_SETTING_OFF, true) == 0);
	CHECK(RayScene::shadow_cast_flags(RSE::SHADOW_CASTING_SETTING_SHADOWS_ONLY, true) == RayScene::MATERIAL_FLAG_SHADOW_ONLY);
}

TEST_CASE("[RayScene] Shadow and bounce rays per cast setting") {
	struct Role {
		const char *name;
		RSE::ShadowCastingSetting setting;
		bool occluder;
		bool shadow_stops;
		bool bounce_stops;
	};
	const Role roles[] = {
		{ "caster, and the sun cap as ray scene only", RSE::SHADOW_CASTING_SETTING_ON, false, true, true },
		{ "double sided caster", RSE::SHADOW_CASTING_SETTING_DOUBLE_SIDED, false, true, true },
		{ "outside quiet caster, and a culled room's quiet mesh", RSE::SHADOW_CASTING_SETTING_OFF, false, false, true },
		{ "pane patch, cookie on or off", RSE::SHADOW_CASTING_SETTING_SHADOWS_ONLY, false, true, false },
		{ "ray ground: cast off with the occluder opt in", RSE::SHADOW_CASTING_SETTING_OFF, true, true, true },
		{ "caster with the occluder opt in", RSE::SHADOW_CASTING_SETTING_ON, true, true, true },
		{ "pane patch with the occluder opt in", RSE::SHADOW_CASTING_SETTING_SHADOWS_ONLY, true, true, false },
	};
	for (const Role &role : roles) {
		INFO(role.name);
		const uint32_t flags = RayScene::shadow_cast_flags(role.setting, role.occluder);
		CHECK(stops(flags, true) == role.shadow_stops);
		CHECK(stops(flags, false) == role.bounce_stops);
	}
}

TEST_CASE("[RayScene] A skipped material passes every ray whatever the cast setting") {
	for (RSE::ShadowCastingSetting setting : SETTINGS) {
		for (const bool occluder : { false, true }) {
			INFO("setting ", int(setting), " occluder ", occluder);
			const uint32_t flags = RayScene::shadow_cast_flags(setting, occluder) | RayScene::MATERIAL_FLAG_SKIP;
			CHECK_FALSE(stops(flags, true));
			CHECK_FALSE(stops(flags, false));
		}
	}
}

TEST_CASE("[RayScene] The double sided caster bit goes only onto live cut-out slots") {
	CHECK((RayScene::CANDIDATE_FLAGS & RayScene::MATERIAL_FLAG_SHADOW_TWO_SIDED) == 0);
	const uint32_t double_sided = RayScene::shadow_cast_flags(RSE::SHADOW_CASTING_SETTING_DOUBLE_SIDED);
	const uint32_t live_slots[] = {
		1u << RayScene::MATERIAL_ALPHA_SHIFT,
		5u << RayScene::MATERIAL_ALPHA_SHIFT,
		RayScene::MATERIAL_FLAG_TWO_SIDED | RayScene::MATERIAL_ALPHA_MASK,
	};
	const uint32_t solid_slots[] = {
		0,
		RayScene::MATERIAL_FLAG_TWO_SIDED,
		RayScene::MATERIAL_FLAG_BLEND,
		RayScene::MATERIAL_FLAG_SHADOW_PASS,
	};
	for (const uint32_t slot : live_slots) {
		INFO("live slot ", slot);
		CHECK(RayScene::slot_cast_flags(slot, double_sided) == RayScene::MATERIAL_FLAG_SHADOW_TWO_SIDED);
	}
	for (const uint32_t slot : solid_slots) {
		INFO("solid slot ", slot);
		CHECK(RayScene::slot_cast_flags(slot, double_sided) == 0);
	}
	for (RSE::ShadowCastingSetting setting : SETTINGS) {
		for (const bool occluder : { false, true }) {
			INFO("setting ", int(setting), " occluder ", occluder);
			const uint32_t flags = RayScene::shadow_cast_flags(setting, occluder);
			const uint32_t rest = flags & ~uint32_t(RayScene::MATERIAL_FLAG_SHADOW_TWO_SIDED);
			CHECK(((flags & RayScene::MATERIAL_FLAG_SHADOW_TWO_SIDED) != 0) == (setting == RSE::SHADOW_CASTING_SETTING_DOUBLE_SIDED));
			for (const uint32_t slot : live_slots) {
				CHECK(RayScene::slot_cast_flags(slot, flags) == flags);
			}
			for (const uint32_t slot : solid_slots) {
				CHECK(RayScene::slot_cast_flags(slot, flags) == rest);
			}
			CHECK(stops(flags, true) == stops(rest, true));
			CHECK(stops(flags, false) == stops(rest, false));
		}
	}
}

TEST_CASE("[RayScene] Non-shadow-casting transparent FX skip guard preserves GI opt-ins") {
	CHECK(RayScene::material_skip_non_caster(true, false, -1.0f, false, false));
	CHECK(RayScene::material_skip_non_caster(false, true, -1.0f, false, false));
	CHECK(RayScene::material_skip_non_caster(false, false, -1.0f, false, false));
	CHECK_FALSE(RayScene::material_skip_non_caster(true, true, -1.0f, false, false));
	CHECK_FALSE(RayScene::material_skip_non_caster(true, false, 0.0f, false, false));
	CHECK_FALSE(RayScene::material_skip_non_caster(true, false, 0.5f, false, false));
	CHECK_FALSE(RayScene::material_skip_non_caster(true, false, -1.0f, true, false));
	CHECK_FALSE(RayScene::material_skip_non_caster(true, false, -1.0f, false, true));
	CHECK_FALSE(RayScene::material_skip_non_caster(true, false, -1.0f, false, false, true));
	CHECK_FALSE(RayScene::material_skip_non_caster(false, false, -1.0f, false, false, true));
	CHECK(RayScene::material_skip_non_caster(true, false, -1.0f, false, false, false));
	CHECK_FALSE(RayScene::material_skip_non_caster(true, true, -1.0f, false, false, false));
}

TEST_CASE("[RayScene] The next_pass shadow chain keeps a material when any pass casts") {
	HashMap<uint64_t, bool> casts;
	HashMap<uint64_t, uint64_t> next;
	auto casts_fn = [&](RID p_pass) {
		const bool *found = casts.getptr(p_pass.get_id());
		return !found || *found;
	};
	auto next_fn = [&](RID p_pass) {
		const uint64_t *found = next.getptr(p_pass.get_id());
		return found ? RID::from_uint64(*found) : RID();
	};

	casts[1] = true;
	CHECK(RayScene::material_chain_casts_shadows(RID::from_uint64(1), casts_fn, next_fn));

	casts[1] = false;
	CHECK_FALSE(RayScene::material_chain_casts_shadows(RID::from_uint64(1), casts_fn, next_fn));

	next[1] = 2;
	casts[2] = false;
	CHECK_FALSE(RayScene::material_chain_casts_shadows(RID::from_uint64(1), casts_fn, next_fn));

	casts[2] = true;
	CHECK(RayScene::material_chain_casts_shadows(RID::from_uint64(1), casts_fn, next_fn));

	CHECK_FALSE(RayScene::material_chain_casts_shadows(RID(), casts_fn, next_fn));
}

TEST_CASE("[RayScene] A next_pass cycle or an over-long chain terminates as non-casting") {
	HashMap<uint64_t, bool> casts;
	HashMap<uint64_t, uint64_t> next;
	auto casts_fn = [&](RID p_pass) {
		const bool *found = casts.getptr(p_pass.get_id());
		return !found || *found;
	};
	auto next_fn = [&](RID p_pass) {
		const uint64_t *found = next.getptr(p_pass.get_id());
		return found ? RID::from_uint64(*found) : RID();
	};

	casts[1] = false;
	casts[2] = false;
	next[1] = 2;
	next[2] = 1;
	CHECK_FALSE(RayScene::material_chain_casts_shadows(RID::from_uint64(1), casts_fn, next_fn));

	for (uint64_t i = 1; i <= 20; i++) {
		casts[i] = false;
		next[i] = i + 1;
	}
	casts[21] = true;
	CHECK_FALSE(RayScene::material_chain_casts_shadows(RID::from_uint64(1), casts_fn, next_fn));
}

TEST_CASE("[RayScene] The additive skip honors the project setting") {
	CHECK(RayScene::material_skip_additive(true, true));
	CHECK_FALSE(RayScene::material_skip_additive(true, false));
	CHECK_FALSE(RayScene::material_skip_additive(false, true));
	CHECK_FALSE(RayScene::material_skip_additive(false, false));
}

TEST_CASE("[RayScene] Material and shader change serials advance on edits") {
	RendererRD::MaterialStorage *ms = RendererRD::MaterialStorage::get_singleton();
	if (!ms) {
		MESSAGE("SKIP: renderer material storage unavailable.");
		return;
	}
	const RID parent = ms->material_allocate();
	const RID next = ms->material_allocate();
	ms->material_initialize(parent);
	ms->material_initialize(next);
	const uint64_t s0 = RendererRD::ray_scene_material_change_serial(parent);
	CHECK(s0 != 0);
	ms->material_set_param(parent, StringName("roughness"), 0.5f);
	const uint64_t s1 = RendererRD::ray_scene_material_change_serial(parent);
	CHECK(s1 != s0);
	ms->material_set_next_pass(parent, next);
	const uint64_t s2 = RendererRD::ray_scene_material_change_serial(parent);
	CHECK(s2 != s1);
	ms->material_set_param(next, StringName("roughness"), 0.25f);
	CHECK(RendererRD::ray_scene_material_change_serial(parent) != s2);
	ms->material_free(parent);
	ms->material_free(next);
	CHECK(RendererRD::ray_scene_material_change_serial(parent) == 0);

	const RID shader = ms->shader_allocate();
	ms->shader_initialize(shader);
	const uint64_t sh0 = RendererRD::ray_scene_shader_code_serial();
	ms->shader_set_code(shader, "shader_type spatial;\nvoid fragment() {}\n");
	CHECK(RendererRD::ray_scene_shader_code_serial() != sh0);
	ms->shader_free(shader);
}

TEST_CASE("[RayScene] Assembled triangle compaction defers small evictions and compacts at threshold") {
	CHECK_FALSE(RayScene::should_compact_assembled_triangles(0, 0));
	CHECK_FALSE(RayScene::should_compact_assembled_triangles(0, 1000000));
	CHECK(RayScene::should_compact_assembled_triangles(1, 0));
	CHECK_FALSE(RayScene::should_compact_assembled_triangles(50000, 10000000));
	CHECK_FALSE(RayScene::should_compact_assembled_triangles(2499999, 10000000));
	CHECK(RayScene::should_compact_assembled_triangles(2500000, 10000000));
	CHECK(RayScene::should_compact_assembled_triangles(4000000, 30000000));
}

} // namespace TestRaySceneCast

#endif
