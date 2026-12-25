/**************************************************************************/
/*  ddgi_light_tracker.h                                                  */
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

#include "GardenCore/rendering/gi_stack/ray_scene.h"

#include "core/math/aabb.h"
#include "core/math/vector3.h"
#include "core/templates/local_vector.h"
#include "core/templates/rid.h"

namespace RendererRD {

class DDGILightTracker {
public:
	static constexpr uint32_t MAX_BOXES = 32;
	static constexpr uint32_t MAX_PENDING = 1024;
	static constexpr uint64_t RATE_FRAMES = 8;
	static constexpr uint32_t MAX_EVENTS = 64;

	struct Box {
		Vector3 center;
		float half = 0.0f;
	};

	struct Event {
		Vector3 center;
		float half = 0.0f;
		uint32_t since_last = UINT32_MAX;
	};

	struct Stats {
		uint32_t fired = 0;
		uint32_t dispatched = 0;
		uint32_t dispatches = 0;
		uint64_t touched = 0;
		double share_sum = 0.0;
		uint32_t total_probes = 0;
	};

	static void begin(bool p_enabled, uint64_t p_frame, float p_spacing, bool p_list = false);
	static void observe(RID p_light, const RayScene::Light &p_data, const Vector3 &p_anchor);
	static void end();
	static void take(LocalVector<Box> &r_boxes);
	static uint32_t pending_count();
	static uint64_t events_since(uint64_t p_serial, LocalVector<Event> &r_events);
	static Stats &stats();
	static constexpr uint32_t MAX_GEOMETRY = 4096;
	static void geometry_begin(bool p_enabled, float p_min_size = 0.0f);
	static void post_geometry_all();
	static bool geometry_counts(const AABB &p_box);
	static void geometry_claim(uint64_t p_source, uint64_t p_frame);
	static bool geometry_tracking();
	static uint64_t geometry_source();
	static void post_geometry(const AABB &p_box);
	static bool take_geometry(LocalVector<AABB> &r_boxes);
};

} // namespace RendererRD
