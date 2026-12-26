/**************************************************************************/
/*  renderer_scene_seen_depth.h                                           */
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

#include "core/math/projection.h"
#include "core/math/transform_3d.h"
#include "core/math/vector2i.h"
#include "core/object/object_id.h"
#include "core/templates/safe_refcount.h"

#include <cfloat>

class RendererSceneSeenDepth {
public:
	static constexpr int MAX_CELLS = 160;
	static constexpr int MAX_LEVELS = 9;
	static constexpr uint32_t MAX_PICTURES_OLD = 5;
	static constexpr float MAX_MOVED = 1.0f;
	static constexpr float MAX_SPEED = 40.0f;
	static constexpr float MAX_TURNED_PIXELS = 0.01f;
	static constexpr float LEAST_AHEAD = 0.05f;
	static constexpr float MAX_SECONDS_OLD = 0.01f;
	static constexpr float NEAR_THINGS_SPEED = 3.0f;
	static constexpr float NEAREST_WHILE_TURNING = 2.5f;

	enum Kind {
		KIND_OBJECTS = 1,
		KIND_LAMPS = 2,
		KIND_EDGES = 4,
	};

	struct Range {
		float farthest = 0.0f;
		float nearest = 0.0f;
	};

	struct View {
		Transform3D transform;
		Projection projection;
		Size2i size;
		int cell_pixels = 0;
		ObjectID render_buffers;
		uint64_t picture = 0;
		uint64_t usec = 0;
	};

private:
	struct Opening {
		float beside = 0.0f;
		float from = FLT_MAX;
		float to = -FLT_MAX;
	};

	Range ranges[MAX_CELLS * MAX_CELLS * 2];
	Size2i level_sizes[MAX_LEVELS];
	uint32_t level_starts[MAX_LEVELS] = {};
	int level_count = 0;

	View view;
	Vector3 view_x;
	Vector3 view_y;
	Vector3 view_z;
	float scale_x = 0.0f;
	float scale_y = 0.0f;
	float offset_x = 0.0f;
	float offset_y = 0.0f;
	float margin = 0.0f;

	bool ready = false;
	bool turned = false;
	bool follows_edges = false;
	Opening openings[4];
	float drift = 0.0f;
	float slack = 0.0f;
	float nearest_allowed = 0.0f;
	float nearest_while_turning = 0.0f;

	SafeNumeric<uint32_t> asked;
	SafeNumeric<uint32_t> hidden;

	void _find_openings(const Vector2 p_corners[4], const Vector3 &p_step, float p_widest);
	bool _shows_more(float p_min_x, float p_min_y, float p_max_x, float p_max_y, float p_ahead) const;

public:
	static RendererSceneSeenDepth shared;

	static Size2i get_cells(const Size2i &p_size, int p_cell_pixels) { return Size2i(MAX(1, p_size.x / p_cell_pixels), MAX(1, p_size.y / p_cell_pixels)); }

	void fill(const View &p_view, const Range *p_ranges);
	bool prepare(ObjectID p_render_buffers, const Transform3D &p_transform, const Projection &p_projection, uint64_t p_picture, uint64_t p_usec, bool p_follows_edges = false);
	bool hides(const real_t p_bounds[6]) const;
	void count(uint32_t p_asked, uint32_t p_hidden) {
		asked.add(p_asked);
		hidden.add(p_hidden);
	}
	uint32_t get_asked() const { return asked.get(); }
	uint32_t get_hidden() const { return hidden.get(); }
};
